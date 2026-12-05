#include "ui/Icons.hpp"

#include <QHash>
#include <QPainter>
#include <QPixmapCache>
#include <QSvgRenderer>

namespace folio::ui {

namespace {

const char* svgBodyFor(IconId id) {
    switch (id) {
        case IconId::BrandLogo:
            return R"SVG(
                <svg viewBox="0 0 32 32" xmlns="http://www.w3.org/2000/svg">
                  <rect x="3" y="5" width="18" height="23" rx="1" fill="#3A3E47"/>
                  <rect x="8" y="3" width="20" height="24" rx="1" fill="#F26419"/>
                  <path d="M21 3v6h7" fill="#FDBA74"/>
                  <rect x="12" y="13" width="12" height="2" fill="#FFFFFF"/>
                  <rect x="12" y="17.5" width="9" height="2" fill="#FFEDD5"/>
                  <rect x="12" y="22" width="6" height="2" fill="#FFEDD5"/>
                </svg>
            )SVG";
        case IconId::Search:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><circle cx="11" cy="11" r="7"/><path d="m20 20-3.5-3.5"/></svg>)";
        case IconId::Grid:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><rect x="3" y="3" width="7" height="7" rx="1.5"/><rect x="14" y="3" width="7" height="7" rx="1.5"/><rect x="3" y="14" width="7" height="7" rx="1.5"/><rect x="14" y="14" width="7" height="7" rx="1.5"/></svg>)";
        case IconId::Table:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><path d="M8 6h13M8 12h13M8 18h13M3 6h.01M3 12h.01M3 18h.01"/></svg>)";
        case IconId::Scan:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><path d="M3 7V5a2 2 0 0 1 2-2h2M17 3h2a2 2 0 0 1 2 2v2M21 17v2a2 2 0 0 1-2 2h-2M7 21H5a2 2 0 0 1-2-2v-2"/><path d="M7 12h10"/></svg>)";
        case IconId::FolderScan:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><path d="M4 20h16a2 2 0 0 0 2-2V8a2 2 0 0 0-2-2h-7.93a2 2 0 0 1-1.66-.9l-.82-1.2A2 2 0 0 0 7.93 3H4a2 2 0 0 0-2 2v13c0 1.1.9 2 2 2Z"/><path d="M12 10v6M9 13h6"/></svg>)";
        case IconId::FilePdf:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><path d="M14.5 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V7.5L14.5 2z"/><polyline points="14 2 14 8 20 8"/><path d="M8 13h8M8 17h5"/></svg>)";
        case IconId::Inspector:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><rect x="3" y="3" width="18" height="18" rx="2"/><path d="M15 3v18"/></svg>)";
        case IconId::Sun:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="4"/><path d="M12 2v2M12 20v2M4.93 4.93l1.41 1.41M17.66 17.66l1.41 1.41M2 12h2M20 12h2M6.34 17.66l-1.41 1.41M19.07 4.93l-1.41 1.41"/></svg>)";
        case IconId::Moon:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><path d="M12 3a6 6 0 0 0 9 9 9 9 0 1 1-9-9Z"/></svg>)";
        case IconId::Library:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><path d="m16 6 4 14M12 6v14M8 8v12M4 4v16"/></svg>)";
        case IconId::Clock:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="9"/><polyline points="12 7 12 12 15.5 14"/></svg>)";
        case IconId::StarOutline:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><polygon points="12 2 15.09 8.26 22 9.27 17 14.14 18.18 21.02 12 17.77 5.82 21.02 7 14.14 2 9.27 8.91 8.26 12 2"/></svg>)";
        case IconId::StarFilled:
            return R"(<svg viewBox="0 0 24 24" fill="CURRENT" stroke="CURRENT" stroke-width="1.6" stroke-linejoin="round"><polygon points="12 2 15.09 8.26 22 9.27 17 14.14 18.18 21.02 12 17.77 5.82 21.02 7 14.14 2 9.27 8.91 8.26 12 2"/></svg>)";
        case IconId::BookOpen:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><path d="M2 3h6a4 4 0 0 1 4 4v14a3 3 0 0 0-3-3H2z"/><path d="M22 3h-6a4 4 0 0 0-4 4v14a3 3 0 0 1 3-3h7z"/></svg>)";
        case IconId::Inbox:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><polyline points="22 12 16 12 14 15 10 15 8 12 2 12"/><path d="M5.45 5.11 2 12v6a2 2 0 0 0 2 2h16a2 2 0 0 0 2-2v-6l-3.45-6.89A2 2 0 0 0 16.76 4H7.24a2 2 0 0 0-1.79 1.11z"/></svg>)";
        case IconId::Layers:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><polygon points="12 2 2 7 12 12 22 7 12 2"/><polyline points="2 17 12 22 22 17"/><polyline points="2 12 12 17 22 12"/></svg>)";
        case IconId::Zap:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><polygon points="13 2 3 14 12 14 11 22 21 10 12 10 13 2"/></svg>)";
        case IconId::Tag:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><path d="M12 2H2v10l9.29 9.29c.94.94 2.48.94 3.42 0l6.58-6.58c.94-.94.94-2.48 0-3.42L12 2Z"/><path d="M7 7h.01"/></svg>)";
        case IconId::Folder:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><path d="M4 20h16a2 2 0 0 0 2-2V8a2 2 0 0 0-2-2h-7.93a2 2 0 0 1-1.66-.9l-.82-1.2A2 2 0 0 0 7.93 3H4a2 2 0 0 0-2 2v13c0 1.1.9 2 2 2Z"/></svg>)";
        case IconId::ChevronLeft:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><polyline points="15 18 9 12 15 6"/></svg>)";
        case IconId::ChevronRight:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><polyline points="9 18 15 12 9 6"/></svg>)";
        case IconId::ZoomIn:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><circle cx="11" cy="11" r="7"/><line x1="21" y1="21" x2="16.65" y2="16.65"/><line x1="11" y1="8" x2="11" y2="14"/><line x1="8" y1="11" x2="14" y2="11"/></svg>)";
        case IconId::ZoomOut:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><circle cx="11" cy="11" r="7"/><line x1="21" y1="21" x2="16.65" y2="16.65"/><line x1="8" y1="11" x2="14" y2="11"/></svg>)";
        case IconId::FitWidth:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><path d="M3 5v14M21 5v14M7 12h10M10 9l-3 3 3 3M14 9l3 3-3 3"/></svg>)";
        case IconId::FitPage:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><path d="M15 3h6v6M9 21H3v-6M21 3l-7 7M3 21l7-7"/></svg>)";
        case IconId::RotateCw:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><path d="M21 12a9 9 0 1 1-9-9c2.52 0 4.93 1 6.74 2.74L21 8"/><path d="M21 3v5h-5"/></svg>)";
        case IconId::Outline:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><rect x="3" y="3" width="18" height="18" rx="2"/><path d="M9 3v18"/></svg>)";
        case IconId::ExternalLink:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><path d="M18 13v6a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V8a2 2 0 0 1 2-2h6"/><polyline points="15 3 21 3 21 9"/><line x1="10" y1="14" x2="21" y2="3"/></svg>)";
        case IconId::Close:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M18 6 6 18M6 6l12 12"/></svg>)";
        case IconId::Trash:
            return R"(<svg viewBox="0 0 24 24" fill="none" stroke="CURRENT" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><polyline points="3 6 5 6 21 6"/><path d="M19 6v14a2 2 0 0 1-2 2H7a2 2 0 0 1-2-2V6m3 0V4a2 2 0 0 1 2-2h4a2 2 0 0 1 2 2v2"/></svg>)";
    }
    return "";
}

} // namespace

QPixmap vectorPixmap(IconId id, const QColor& color, int sizePx) {
    const QString key = QString("vec_%1_%2_%3").arg(static_cast<int>(id)).arg(color.name(QColor::HexArgb)).arg(sizePx);
    QPixmap pm;
    if (QPixmapCache::find(key, &pm)) return pm;

    QByteArray svg = svgBodyFor(id);
    svg.replace("CURRENT", color.name().toUtf8());

    constexpr int DPR = 2; // Render at 2x for sharp HiDPI displays
    QPixmap out(sizePx * DPR, sizePx * DPR);
    out.fill(Qt::transparent);
    out.setDevicePixelRatio(DPR);

    QSvgRenderer renderer(svg);
    QPainter p(&out);
    renderer.render(&p, QRectF(0, 0, sizePx, sizePx));
    p.end();

    QPixmapCache::insert(key, out);
    return out;
}

QIcon vectorIcon(IconId id, const QColor& color, int sizePx) {
    return QIcon(vectorPixmap(id, color, sizePx));
}

} // namespace folio::ui
