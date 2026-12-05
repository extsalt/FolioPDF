; =============================================================================
; FolioPDF - High-Performance x86-64 SIMD Assembly Kernels (NASM)
; Supports both Win64 ABI (-DFORMAT_WIN64) and System V AMD64 ABI
;
; Kernels:
;   1. asm_detect_cpu_features   - CPUID + XGETBV detection (SSE4.2 / AVX2)
;   2. asm_crc32c_hw             - Hardware CRC32C (8 bytes/step) for fast hashing
;   3. asm_avx2_lowercase_ascii  - 32-byte/cycle branchless ASCII lowercase
;   4. asm_avx2_ci_contains      - 32-byte/cycle case-insensitive substring search
;   5. asm_avx2_invert_bgra_page - 32-byte/cycle PDF page dark-mode inversion
; =============================================================================

default rel

%ifdef WIN64
    %define ARG1 rcx
    %define ARG2 rdx
    %define ARG3 r8
    %define ARG4 r9
%else
    %define ARG1 rdi
    %define ARG2 rsi
    %define ARG3 rdx
    %define ARG4 rcx
%endif

section .rodata align=32
align 32
const_add63:    times 32 db 0x3F      ; +'?' (128 - 'A' = 63)
const_limit:    times 32 db 0x9A      ; -102 signed (26 ^ 0x80)
const_bit5:     times 32 db 0x20      ; ASCII case bit
const_inv_mask: times 8  dd 0x00FFFFFF ; Invert B,G,R keep Alpha in BGRA32

section .text

; -----------------------------------------------------------------------------
; uint32_t asm_detect_cpu_features(void)
; Returns: bit 0 = SSE4.2, bit 1 = AVX2 (OS-enabled)
; -----------------------------------------------------------------------------
global asm_detect_cpu_features
asm_detect_cpu_features:
    push rbx
    xor r8d, r8d                ; result flags = 0

    ; Check max leaf
    xor eax, eax
    cpuid
    cmp eax, 1
    jb .done

    ; Leaf 1: ECX bit 20 = SSE4.2, bit 27 = OSXSAVE, bit 28 = AVX
    mov eax, 1
    xor ecx, ecx
    cpuid
    test ecx, (1 << 20)
    jz .check_avx
    or r8d, 1                   ; SSE4.2 supported

.check_avx:
    ; Need both OSXSAVE (bit 27) and AVX (bit 28)
    mov edx, ecx
    and edx, ((1 << 27) | (1 << 28))
    cmp edx, ((1 << 27) | (1 << 28))
    jne .done

    ; Verify XMM + YMM state enabled by OS via XGETBV(0)
    xor ecx, ecx
    xgetbv
    and eax, 6
    cmp eax, 6
    jne .done

    ; Leaf 7 subleaf 0: EBX bit 5 = AVX2
    xor eax, eax
    cpuid
    cmp eax, 7
    jb .done
    mov eax, 7
    xor ecx, ecx
    cpuid
    test ebx, (1 << 5)
    jz .done
    or r8d, 2                   ; AVX2 supported

.done:
    mov eax, r8d
    pop rbx
    ret

; -----------------------------------------------------------------------------
; uint64_t asm_crc32c_hw(uint64_t seed, const uint8_t* data, size_t len)
; Win64: rcx=seed, rdx=data, r8=len
; SysV:  rdi=seed, rsi=data, rdx=len
; -----------------------------------------------------------------------------
global asm_crc32c_hw
asm_crc32c_hw:
    mov rax, ARG1               ; seed
    mov r10, ARG2               ; data
    mov r11, ARG3               ; len

    cmp r11, 8
    jb .tail_bytes

.loop_qword:
    crc32 rax, qword [r10]
    add r10, 8
    sub r11, 8
    cmp r11, 8
    jae .loop_qword

.tail_bytes:
    test r11, r11
    jz .crc_done
.loop_byte:
    crc32 eax, byte [r10]
    inc r10
    dec r11
    jnz .loop_byte

.crc_done:
    ret

; -----------------------------------------------------------------------------
; void asm_avx2_lowercase_ascii(const uint8_t* src, uint8_t* dst, size_t len)
; Win64: rcx=src, rdx=dst, r8=len
; SysV:  rdi=src, rsi=dst, rdx=len
; -----------------------------------------------------------------------------
global asm_avx2_lowercase_ascii
asm_avx2_lowercase_ascii:
    mov r10, ARG1               ; src
    mov r11, ARG2               ; dst
    mov rax, ARG3               ; len

    cmp rax, 32
    jb .tail_scalar

    vmovdqa ymm3, [const_add63]
    vmovdqa ymm4, [const_limit]
    vmovdqa ymm5, [const_bit5]

.loop_32:
    vmovdqu ymm0, [r10]
    vpaddb ymm1, ymm0, ymm3     ; (b + 63)
    vpcmpgtb ymm1, ymm4, ymm1   ; -102 > (b + 63) => 0xFF if 'A'..'Z'
    vpand ymm1, ymm1, ymm5      ; 0x20 if uppercase
    vpor ymm0, ymm0, ymm1
    vmovdqu [r11], ymm0
    add r10, 32
    add r11, 32
    sub rax, 32
    cmp rax, 32
    jae .loop_32

    vzeroupper

.tail_scalar:
    test rax, rax
    jz .lower_done
.loop_1:
    movzx ecx, byte [r10]
    lea edx, [ecx - 'A']
    cmp edx, 25
    ja .store_1
    or ecx, 0x20
.store_1:
    mov [r11], cl
    inc r10
    inc r11
    dec rax
    jnz .loop_1

.lower_done:
    ret

; -----------------------------------------------------------------------------
; int asm_avx2_ci_contains(const char* hay, size_t hlen,
;                          const char* needle_lower, size_t nlen)
; Returns 1 if needle_lower (already ASCII lowercase) occurs in hay
; (case-insensitive for ASCII A-Z), else 0.
; Win64: rcx=hay, rdx=hlen, r8=needle_lower, r9=nlen
; SysV:  rdi=hay, rsi=hlen, rdx=needle_lower, rcx=nlen
; -----------------------------------------------------------------------------
global asm_avx2_ci_contains
asm_avx2_ci_contains:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15

%ifdef WIN64
    mov r10, rcx                ; hay
    mov r11, rdx                ; hlen
    mov r12, r8                 ; needle_lower
    mov r13, r9                 ; nlen
%else
    mov r10, rdi                ; hay
    mov r11, rsi                ; hlen
    mov r12, rdx                ; needle_lower
    mov r13, rcx                ; nlen
%endif

    test r13, r13
    jz .found_early             ; empty needle always matches
    cmp r11, r13
    jb .not_found_early

    ; Search window = hlen - nlen + 1 starting positions
    mov r14, r11
    sub r14, r13
    inc r14                     ; remaining start positions

    movzx eax, byte [r12]       ; first char of needle_lower
    cmp r14, 32
    jb .scalar_outer

    vmovdqa ymm3, [const_add63]
    vmovdqa ymm4, [const_limit]
    vmovdqa ymm5, [const_bit5]
    vmovd xmm2, eax
    vpbroadcastb ymm2, xmm2     ; broadcast needle[0] across 32 bytes

.avx_loop:
    vmovdqu ymm0, [r10]
    vpaddb ymm1, ymm0, ymm3
    vpcmpgtb ymm1, ymm4, ymm1
    vpand ymm1, ymm1, ymm5
    vpor ymm0, ymm0, ymm1       ; lowercased 32 bytes of hay
    vpcmpeqb ymm0, ymm0, ymm2
    vpmovmskb ebx, ymm0         ; 32-bit mask of candidate positions
    test ebx, ebx
    jz .avx_next

    cmp r13, 1
    je .found_avx               ; 1-char needle matched!

.check_candidates:
    bsf ecx, ebx                ; lowest set bit index (0..31)
    ; Verify needle[1..nlen-1] at hay + rcx + 1
    lea r15, [r10 + rcx + 1]
    mov rbp, 1
.verify_loop:
    cmp rbp, r13
    je .found_avx
    movzx eax, byte [r15 + rbp - 1]
    lea edx, [eax - 'A']
    cmp edx, 25
    ja .no_fold_v
    or eax, 0x20
.no_fold_v:
    cmp al, byte [r12 + rbp]
    jne .candidate_mismatch
    inc rbp
    jmp .verify_loop

.candidate_mismatch:
    btr ebx, ecx                ; clear tested bit
    test ebx, ebx
    jnz .check_candidates

.avx_next:
    add r10, 32
    sub r14, 32
    cmp r14, 32
    jae .avx_loop

    vzeroupper

.scalar_outer:
    test r14, r14
    jz .not_found_early
    movzx r8d, byte [r12]       ; needle[0]

.scalar_pos_loop:
    movzx eax, byte [r10]
    lea edx, [eax - 'A']
    cmp edx, 25
    ja .no_fold_s0
    or eax, 0x20
.no_fold_s0:
    cmp al, r8b
    jne .scalar_next

    mov rbp, 1
.scalar_verify:
    cmp rbp, r13
    je .found_early
    movzx eax, byte [r10 + rbp]
    lea edx, [eax - 'A']
    cmp edx, 25
    ja .no_fold_s1
    or eax, 0x20
.no_fold_s1:
    cmp al, byte [r12 + rbp]
    jne .scalar_next
    inc rbp
    jmp .scalar_verify

.scalar_next:
    inc r10
    dec r14
    jnz .scalar_pos_loop

.not_found_early:
    xor eax, eax
    jmp .restore

.found_avx:
    vzeroupper
.found_early:
    mov eax, 1

.restore:
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; -----------------------------------------------------------------------------
; void asm_avx2_invert_bgra_page(uint8_t* pixels, size_t byte_len)
; Inverts RGB channels while preserving Alpha (0x00FFFFFF XOR) for instant
; dark-mode PDF rendering at 32 bytes/cycle.
; Win64: rcx=pixels, rdx=byte_len
; SysV:  rdi=pixels, rsi=byte_len
; -----------------------------------------------------------------------------
global asm_avx2_invert_bgra_page
asm_avx2_invert_bgra_page:
    mov r10, ARG1
    mov r11, ARG2

    cmp r11, 32
    jb .inv_tail

    vmovdqa ymm1, [const_inv_mask]
.inv_loop_32:
    vmovdqu ymm0, [r10]
    vpxor ymm0, ymm0, ymm1
    vmovdqu [r10], ymm0
    add r10, 32
    sub r11, 32
    cmp r11, 32
    jae .inv_loop_32

    vzeroupper

.inv_tail:
    cmp r11, 4
    jb .inv_done
.inv_loop_4:
    xor dword [r10], 0x00FFFFFF
    add r10, 4
    sub r11, 4
    cmp r11, 4
    jae .inv_loop_4

.inv_done:
    ret
