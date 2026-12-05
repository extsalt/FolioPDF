#include "ui/Theme.hpp"

#include <QDateTime>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace folio::ui {

namespace {

ThemeColors makeDarkTheme() {
    ThemeColors t;
    t.isDark         = true;
    t.windowBg       = QColor("#16171A"); // Utilitarian dark slate
    t.sidebarBg      = QColor("#1E2024"); // Flat toolbar / dock surface
    t.cardBg         = QColor("#222429");
    t.cardHoverBg    = QColor("#2A2D34");
    t.cardSelectedBg = QColor("#362519"); // Subtle warm orange-tinted selection
    t.inputBg        = QColor("#121316");
    t.border         = QColor("#30333B"); // Crisp 1px structural divider
    t.borderStrong   = QColor("#454A54");
    t.accent         = QColor("#F26419"); // Signature VLC Traffic-Orange accent
    t.accentSoft     = QColor(242, 100, 25, 38);
    t.textPrimary    = QColor("#ECEEF2");
    t.textSecondary  = QColor("#A6ACB8");
    t.textMuted      = QColor("#727885");
    t.starGold       = QColor("#F59E0B");
    t.badgeBg        = QColor(18, 19, 22, 235);
    t.badgeText      = QColor("#ECEEF2");
    t.progressTrack  = QColor("#30333B");
    return t;
}

ThemeColors makeLightTheme() {
    ThemeColors t;
    t.isDark         = false;
    t.windowBg       = QColor("#FFFFFF"); // Crisp paper-white canvas
    t.sidebarBg      = QColor("#F0F1F3"); // Classic VLC desktop neutral gray
    t.cardBg         = QColor("#F7F8FA");
    t.cardHoverBg    = QColor("#EAECEF");
    t.cardSelectedBg = QColor("#FDEEE4");
    t.inputBg        = QColor("#FFFFFF");
    t.border         = QColor("#D0D3D9");
    t.borderStrong   = QColor("#A9AFB9");
    t.accent         = QColor("#E05A14"); // Crisp VLC Orange
    t.accentSoft     = QColor(224, 90, 20, 28);
    t.textPrimary    = QColor("#141518");
    t.textSecondary  = QColor("#4A4F58");
    t.textMuted      = QColor("#7B818C");
    t.starGold       = QColor("#D97706");
    t.badgeBg        = QColor(20, 21, 24, 228);
    t.badgeText      = QColor("#FFFFFF");
    t.progressTrack  = QColor("#D6D9DF");
    return t;
}

ThemeColors g_theme = makeDarkTheme();

} // namespace

const ThemeColors& currentTheme() {
    return g_theme;
}

void setDarkTheme(bool dark) {
    g_theme = dark ? makeDarkTheme() : makeLightTheme();
}

QString buildAppStyleSheet(const ThemeColors& t) {
    // VLC Utilitarian Geometry: sharp 0px-2px edges, dense packing, 1px structural dividers
    return QString(R"(
        QMainWindow, QDialog {
            background-color: %1;
            color: %2;
            font-family: "Segoe UI", "Noto Sans", sans-serif;
            font-size: 12px;
        }
        QWidget {
            color: %2;
        }
        QMenuBar {
            background-color: %10;
            color: %2;
            border-bottom: 1px solid %3;
            padding: 1px 4px;
            spacing: 2px;
        }
        QMenuBar::item {
            background: transparent;
            padding: 4px 9px;
            border-radius: 0px;
        }
        QMenuBar::item:selected {
            background-color: %7;
            color: %2;
        }
        QMenuBar::item:pressed {
            background-color: %5;
            color: #FFFFFF;
        }
        QSplitter::handle {
            background-color: %3;
            width: 1px;
            height: 1px;
        }
        QLineEdit, QPlainTextEdit, QComboBox, QSpinBox {
            background-color: %4;
            color: %2;
            border: 1px solid %3;
            border-radius: 2px;
            padding: 3px 7px;
            selection-background-color: %5;
            selection-color: #FFFFFF;
        }
        QLineEdit:focus, QPlainTextEdit:focus, QComboBox:focus, QSpinBox:focus {
            border: 1px solid %5;
        }
        QLineEdit#cmdSearchEdit {
            background: transparent;
            border: none;
            padding: 2px 4px;
            font-size: 12px;
        }
        QLineEdit#cmdSearchEdit:focus {
            border: none;
        }
        QWidget#searchCapsule {
            background-color: %4;
            border: 1px solid %3;
            border-radius: 2px;
        }
        QWidget#searchCapsule:hover {
            border-color: %8;
        }
        QWidget#segmentedCapsule {
            background-color: %4;
            border: 1px solid %3;
            border-radius: 2px;
        }
        QWidget#segmentedCapsule QPushButton {
            background: transparent;
            border: none;
            border-radius: 0px;
            padding: 3px 9px;
            margin: 0px;
        }
        QWidget#segmentedCapsule QPushButton:hover {
            background-color: %7;
        }
        QWidget#segmentedCapsule QPushButton:checked {
            background-color: %5;
            color: #FFFFFF;
            font-weight: 600;
        }
        QComboBox::drop-down {
            border: none;
            width: 18px;
        }
        QComboBox QAbstractItemView {
            background-color: %6;
            color: %2;
            border: 1px solid %8;
            selection-background-color: %5;
            selection-color: #FFFFFF;
            outline: none;
        }
        QPushButton {
            background-color: %6;
            color: %2;
            border: 1px solid %3;
            border-radius: 2px;
            padding: 4px 10px;
            font-weight: 500;
        }
        QPushButton:hover {
            background-color: %7;
            border-color: %8;
        }
        QPushButton:pressed {
            background-color: %9;
        }
        QPushButton:checked {
            background-color: %5;
            color: #FFFFFF;
            border-color: %5;
        }
        QPushButton#primaryBtn {
            background-color: %5;
            color: #FFFFFF;
            border: 1px solid %5;
            font-weight: 600;
        }
        QPushButton#primaryBtn:hover {
            background-color: #D9550F;
            border-color: #D9550F;
        }
        QPushButton#ghostBtn {
            background-color: transparent;
            border: 1px solid transparent;
            border-radius: 2px;
            padding: 4px 7px;
        }
        QPushButton#ghostBtn:hover {
            background-color: %7;
            border-color: %3;
        }
        QPushButton#ghostBtn:checked {
            background-color: %9;
            color: %5;
            border-color: %5;
        }
        QListWidget, QTreeWidget {
            background-color: transparent;
            border: none;
            outline: none;
        }
        QListWidget::item, QTreeWidget::item {
            padding: 4px 6px;
            border-radius: 0px;
            margin: 0px;
        }
        QListWidget::item:hover, QTreeWidget::item:hover {
            background-color: %7;
        }
        QListWidget::item:selected, QTreeWidget::item:selected {
            background-color: %9;
            color: %2;
            border-left: 2px solid %5;
            font-weight: 600;
        }
        QListView, QTableView {
            background-color: %1;
            alternate-background-color: %10;
            border: none;
            outline: none;
            gridline-color: %3;
        }
        QTableView::item {
            padding: 2px 6px;
            border-bottom: 1px solid %3;
        }
        QTableView::item:hover {
            background-color: %7;
        }
        QTableView::item:selected {
            background-color: %9;
            color: %2;
        }
        QHeaderView::section {
            background-color: %10;
            color: %11;
            border: none;
            border-right: 1px solid %3;
            border-bottom: 1px solid %3;
            padding: 4px 8px;
            font-weight: 600;
            font-size: 11px;
        }
        QTabWidget::pane {
            border: none;
            background-color: %1;
        }
        QTabBar {
            background-color: %10;
            border-bottom: 1px solid %3;
        }
        QTabBar::tab {
            background-color: %10;
            color: %11;
            padding: 6px 12px;
            border-right: 1px solid %3;
            border-bottom: 2px solid transparent;
            min-width: 100px;
            max-width: 220px;
        }
        QTabBar::tab:hover {
            color: %2;
            background-color: %7;
        }
        QTabBar::tab:selected {
            background-color: %1;
            color: %2;
            border-bottom: 2px solid %5;
            font-weight: 600;
        }
        QSlider::groove:horizontal {
            height: 4px;
            background: %3;
            border-radius: 0px;
        }
        QSlider::sub-page:horizontal {
            background: %5;
            border-radius: 0px;
        }
        QSlider::handle:horizontal {
            background: %2;
            border: 1px solid %5;
            width: 10px;
            height: 12px;
            margin: -4px 0;
            border-radius: 1px;
        }
        QMenu {
            background-color: %6;
            color: %2;
            border: 1px solid %8;
            border-radius: 0px;
            padding: 3px;
        }
        QMenu::item {
            padding: 5px 18px 5px 10px;
            border-radius: 0px;
        }
        QMenu::item:selected {
            background-color: %5;
            color: #FFFFFF;
        }
        QMenu::separator {
            height: 1px;
            background: %3;
            margin: 3px 4px;
        }
        QScrollBar:vertical {
            background: %10;
            width: 11px;
            margin: 0px;
            border-left: 1px solid %3;
        }
        QScrollBar::handle:vertical {
            background: %8;
            border-radius: 0px;
            min-height: 28px;
            margin: 1px;
        }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
            height: 0px;
        }
        QScrollBar:horizontal {
            background: %10;
            height: 11px;
            margin: 0px;
            border-top: 1px solid %3;
        }
        QScrollBar::handle:horizontal {
            background: %8;
            border-radius: 0px;
            min-width: 28px;
            margin: 1px;
        }
        QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal {
            width: 0px;
        }
        QStatusBar {
            background-color: %10;
            color: %11;
            border-top: 1px solid %3;
            font-size: 11px;
        }
        QProgressBar {
            background-color: %4;
            border: 1px solid %3;
            border-radius: 0px;
            text-align: center;
            height: 6px;
        }
        QProgressBar::chunk {
            background-color: %5;
            border-radius: 0px;
        }
    )")
        .arg(t.windowBg.name())
        .arg(t.textPrimary.name())
        .arg(t.border.name())
        .arg(t.inputBg.name())
        .arg(t.accent.name())
        .arg(t.cardBg.name())
        .arg(t.cardHoverBg.name())
        .arg(t.borderStrong.name())
        .arg(t.cardSelectedBg.name())
        .arg(t.sidebarBg.name())
        .arg(t.textSecondary.name());
}

void applyNativeTitleBarTheme(QWidget* window, bool dark) {
#ifdef _WIN32
    if (!window) return;
    HWND hwnd = reinterpret_cast<HWND>(window->winId());
    if (!hwnd) return;
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) return;
    using DwmSetAttrFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    auto fn = reinterpret_cast<DwmSetAttrFn>(
        reinterpret_cast<void*>(GetProcAddress(dwm, "DwmSetWindowAttribute")));
    if (fn) {
        BOOL val = dark ? TRUE : FALSE;
        fn(hwnd, 20, &val, sizeof(val));
    }
    FreeLibrary(dwm);
#else
    Q_UNUSED(window);
    Q_UNUSED(dark);
#endif
}

QString formatFileSize(uint64_t bytes) {
    if (bytes < 1024ULL) return QString::number(bytes) + " B";
    if (bytes < 1024ULL * 1024ULL) return QString::number(bytes / 1024.0, 'f', 1) + " KB";
    if (bytes < 1024ULL * 1024ULL * 1024ULL) return QString::number(bytes / (1024.0 * 1024.0), 'f', 1) + " MB";
    return QString::number(bytes / (1024.0 * 1024.0 * 1024.0), 'f', 2) + " GB";
}

QString formatTimestamp(int64_t unixUtc) {
    if (unixUtc <= 0) return "Never";
    QDateTime dt = QDateTime::fromSecsSinceEpoch(unixUtc);
    return dt.toString("yyyy-MM-dd HH:mm");
}

} // namespace folio::ui
