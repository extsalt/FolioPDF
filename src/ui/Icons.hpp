#pragma once

#include <QColor>
#include <QIcon>
#include <QPixmap>

namespace folio::ui {

enum class IconId {
    BrandLogo,
    Search,
    Grid,
    Table,
    Scan,
    FolderScan,
    FilePdf,
    Inspector,
    Sun,
    Moon,
    Library,
    Clock,
    StarOutline,
    StarFilled,
    BookOpen,
    Inbox,
    Layers,
    Zap,
    Tag,
    Folder,
    ChevronLeft,
    ChevronRight,
    ZoomIn,
    ZoomOut,
    FitWidth,
    FitPage,
    RotateCw,
    Outline,
    ExternalLink,
    Close,
    Trash,
};

/// Returns a crisp HiDPI vector QIcon tinted with `color` (BrandLogo preserves its gradient).
QIcon vectorIcon(IconId id, const QColor& color, int sizePx = 18);

/// Returns a crisp HiDPI vector QPixmap tinted with `color`.
QPixmap vectorPixmap(IconId id, const QColor& color, int sizePx = 18);

} // namespace folio::ui
