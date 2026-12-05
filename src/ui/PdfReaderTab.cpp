#include "ui/PdfReaderTab.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace folio::ui {

// ============================================================================
// PdfPageCanvas
// ============================================================================

PdfPageCanvas::PdfPageCanvas(QWidget* parent) : QAbstractScrollArea(parent) {
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    viewport()->setCursor(Qt::IBeamCursor);
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this]() {
        updateCurrentPageFromScroll();
        viewport()->update();
    });
    connect(horizontalScrollBar(), &QScrollBar::valueChanged, this, [this]() {
        viewport()->update();
    });
}

void PdfPageCanvas::setDocument(std::shared_ptr<PdfReaderDocument> doc) {
    m_doc = std::move(doc);
    m_cache.clear();
    m_lruOrder.clear();
    m_searchHitsCache.clear();
    m_selPage = -1;
    m_selNormRect = QRectF();
    rebuildLayout();
}

void PdfPageCanvas::setZoom(double zoom) {
    m_fitMode = FitMode::CustomZoom;
    m_zoom = qBound(0.25, zoom, 4.5);
    rebuildLayout();
    emit zoomChanged(m_zoom);
}

void PdfPageCanvas::setFitMode(FitMode mode) {
    m_fitMode = mode;
    rebuildLayout();
    emit zoomChanged(m_zoom);
}

void PdfPageCanvas::setRotation(int quarterTurns) {
    m_rotation = ((quarterTurns % 4) + 4) % 4;
    invalidateCache();
    m_searchHitsCache.clear();
    rebuildLayout();
}

void PdfPageCanvas::setDarkInvert(bool enabled) {
    if (m_darkInvert == enabled) return;
    m_darkInvert = enabled;
    invalidateCache();
    viewport()->update();
}

void PdfPageCanvas::setSearchQuery(const QString& query) {
    if (m_searchQuery == query) return;
    m_searchQuery = query;
    m_searchHitsCache.clear();
    viewport()->update();
}

void PdfPageCanvas::invalidateCache() {
    m_cache.clear();
    m_lruOrder.clear();
}

float PdfPageCanvas::scrollFraction() const noexcept {
    if (m_pages.empty()) return 0.0f;
    const int pageIdx = qBound(0, m_currentPage, static_cast<int>(m_pages.size()) - 1);
    const QRect& r = m_pages[static_cast<size_t>(pageIdx)].docRect;
    if (r.height() <= 0) return 0.0f;
    int offset = verticalScrollBar()->value() - r.top();
    return qBound(0.0f, static_cast<float>(offset) / static_cast<float>(r.height()), 1.0f);
}

void PdfPageCanvas::scrollToPage(int pageIndex, float extraFrac) {
    if (m_pages.empty()) return;
    pageIndex = qBound(0, pageIndex, static_cast<int>(m_pages.size()) - 1);
    const QRect& r = m_pages[static_cast<size_t>(pageIndex)].docRect;
    int targetY = r.top() - 12 + static_cast<int>(extraFrac * r.height());
    verticalScrollBar()->setValue(qMax(0, targetY));
}

void PdfPageCanvas::rebuildLayout() {
    m_pages.clear();
    m_totalDocHeight = 0;
    m_maxDocWidth = 0;

    if (!m_doc || !m_doc->isOpen()) {
        updateScrollBars();
        viewport()->update();
        return;
    }

    const int n = m_doc->pageCount();
    m_pages.resize(static_cast<size_t>(n));
    const int vpW = qMax(200, viewport()->width() - 48);
    const int vpH = qMax(200, viewport()->height() - 36);

    if (m_fitMode != FitMode::CustomZoom && n > 0) {
        QSizeF pts = m_doc->pageSizePoints(0);
        if (m_rotation % 2 == 1) pts = QSizeF(pts.height(), pts.width());
        const double baseW = pts.width() * (96.0 / 72.0);
        const double baseH = pts.height() * (96.0 / 72.0);
        if (m_fitMode == FitMode::FitWidth && baseW > 1.0) {
            m_zoom = qBound(0.25, vpW / baseW, 4.0);
        } else if (m_fitMode == FitMode::FitPage && baseW > 1.0 && baseH > 1.0) {
            m_zoom = qBound(0.25, qMin(vpW / baseW, vpH / baseH), 4.0);
        }
    }

    constexpr int PAGE_GAP = 20;
    int y = 16;
    const double scale = (96.0 / 72.0) * m_zoom;

    for (int i = 0; i < n; ++i) {
        QSizeF pts = m_doc->pageSizePoints(i);
        m_pages[static_cast<size_t>(i)].basePts = pts;
        if (m_rotation % 2 == 1) pts = QSizeF(pts.height(), pts.width());
        const int w = qMax(40, static_cast<int>(std::lround(pts.width() * scale)));
        const int h = qMax(40, static_cast<int>(std::lround(pts.height() * scale)));
        m_maxDocWidth = qMax(m_maxDocWidth, w);
        m_pages[static_cast<size_t>(i)].docRect = QRect(0, y, w, h);
        y += h + PAGE_GAP;
    }
    m_totalDocHeight = y;

    // Center pages horizontally relative to maxDocWidth or viewport
    const int canvasW = qMax(viewport()->width(), m_maxDocWidth + 32);
    for (auto& pl : m_pages) {
        int x = (canvasW - pl.docRect.width()) / 2;
        pl.docRect.moveLeft(qMax(16, x));
    }

    updateScrollBars();
    viewport()->update();
}

void PdfPageCanvas::updateScrollBars() {
    const int canvasW = qMax(viewport()->width(), m_maxDocWidth + 32);
    horizontalScrollBar()->setRange(0, qMax(0, canvasW - viewport()->width()));
    horizontalScrollBar()->setPageStep(viewport()->width());

    verticalScrollBar()->setRange(0, qMax(0, m_totalDocHeight - viewport()->height()));
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(48);
}

void PdfPageCanvas::updateCurrentPageFromScroll() {
    if (m_pages.empty()) return;
    const int centerY = verticalScrollBar()->value() + viewport()->height() / 3;
    int best = 0;
    for (int i = 0; i < static_cast<int>(m_pages.size()); ++i) {
        const QRect& r = m_pages[static_cast<size_t>(i)].docRect;
        if (r.top() <= centerY) best = i;
        if (r.bottom() >= centerY) break;
    }
    if (best != m_currentPage) {
        m_currentPage = best;
        emit currentPageChanged(m_currentPage, static_cast<int>(m_pages.size()));
        QTimer::singleShot(16, this, &PdfPageCanvas::preRenderAdjacent);
    }
}

void PdfPageCanvas::preRenderAdjacent() {
    if (!m_doc || m_pages.empty()) return;
    const qreal dpr = devicePixelRatioF();
    for (int delta : {1, -1}) {
        const int idx = m_currentPage + delta;
        if (idx < 0 || idx >= static_cast<int>(m_pages.size())) continue;
        const QRect& docR = m_pages[static_cast<size_t>(idx)].docRect;
        const QSize renderPx(qMax(1, static_cast<int>(std::lround(docR.width() * dpr))),
                             qMax(1, static_cast<int>(std::lround(docR.height() * dpr))));
        if (m_cache.find(idx) == m_cache.end()) {
            getOrRenderPage(idx, renderPx);
            break; // Pre-render at most 1 adjacent page per idle tick to keep UI 60 FPS
        }
    }
}

QImage PdfPageCanvas::getOrRenderPage(int pageIndex, const QSize& pxSize) {
    auto it = m_cache.find(pageIndex);
    if (it != m_cache.end() &&
        it->second.size == pxSize &&
        it->second.rotation == m_rotation &&
        it->second.inverted == m_darkInvert) {
        return it->second.image;
    }

    QImage img = m_doc->renderPage(pageIndex, pxSize.width(), pxSize.height(), m_rotation, m_darkInvert);
    if (img.isNull()) return img;

    // Evict oldest pages beyond 8-page LRU budget
    m_lruOrder.erase(std::remove(m_lruOrder.begin(), m_lruOrder.end(), pageIndex), m_lruOrder.end());
    m_lruOrder.push_back(pageIndex);
    while (m_lruOrder.size() > 8) {
        int victim = m_lruOrder.front();
        m_lruOrder.pop_front();
        m_cache.erase(victim);
    }

    m_cache[pageIndex] = CachedPage{pxSize, m_rotation, m_darkInvert, img};
    return img;
}

void PdfPageCanvas::paintEvent(QPaintEvent*) {
    QPainter p(viewport());
    const ThemeColors& t = currentTheme();
    p.fillRect(viewport()->rect(), t.isDark ? QColor("#0B0D11") : QColor("#E6E9F0"));

    if (!m_doc || m_pages.empty()) return;

    const int sx = horizontalScrollBar()->value();
    const int sy = verticalScrollBar()->value();
    const QRect vpDoc(sx, sy, viewport()->width(), viewport()->height());
    const qreal dpr = devicePixelRatioF();

    for (int i = 0; i < static_cast<int>(m_pages.size()); ++i) {
        const QRect& docR = m_pages[static_cast<size_t>(i)].docRect;
        if (!docR.intersects(vpDoc)) continue;

        const QRect drawR = docR.translated(-sx, -sy);

        // Drop shadow
        p.fillRect(drawR.adjusted(3, 4, 3, 4), QColor(0, 0, 0, t.isDark ? 110 : 45));

        const QSize renderPx(qMax(1, static_cast<int>(std::lround(docR.width() * dpr))),
                             qMax(1, static_cast<int>(std::lround(docR.height() * dpr))));
        QImage pageImg = getOrRenderPage(i, renderPx);
        if (!pageImg.isNull()) {
            pageImg.setDevicePixelRatio(dpr);
            p.drawImage(drawR, pageImg);
        } else {
            p.fillRect(drawR, Qt::white);
        }

        // Search hit highlights
        if (!m_searchQuery.isEmpty()) {
            auto hitIt = m_searchHitsCache.find(i);
            if (hitIt == m_searchHitsCache.end()) {
                hitIt = m_searchHitsCache.emplace(i, m_doc->findOnPage(i, m_searchQuery, false, m_rotation)).first;
            }
            p.setPen(QPen(QColor(245, 158, 11, 220), 1.5));
            p.setBrush(QColor(250, 204, 21, 95));
            for (const QRectF& nr : hitIt->second) {
                QRectF hr(drawR.left() + nr.left() * drawR.width(),
                          drawR.top() + nr.top() * drawR.height(),
                          nr.width() * drawR.width(),
                          nr.height() * drawR.height());
                p.drawRect(hr);
            }
        }

        // Active text selection box
        if (m_selPage == i && !m_selNormRect.isNull()) {
            QRectF sr(drawR.left() + m_selNormRect.left() * drawR.width(),
                      drawR.top() + m_selNormRect.top() * drawR.height(),
                      m_selNormRect.width() * drawR.width(),
                      m_selNormRect.height() * drawR.height());
            p.setPen(QPen(t.accent, 1.2));
            p.setBrush(QColor(t.accent.red(), t.accent.green(), t.accent.blue(), 65));
            p.drawRect(sr);
        }
    }
}

void PdfPageCanvas::resizeEvent(QResizeEvent* event) {
    QAbstractScrollArea::resizeEvent(event);
    const int savedPage = m_currentPage;
    const float savedFrac = scrollFraction();
    rebuildLayout();
    if (m_fitMode != FitMode::CustomZoom) {
        scrollToPage(savedPage, savedFrac);
        emit zoomChanged(m_zoom);
    }
}

void PdfPageCanvas::wheelEvent(QWheelEvent* event) {
    if (event->modifiers() & Qt::ControlModifier) {
        const double factor = event->angleDelta().y() > 0 ? 1.12 : 0.89;
        const int savedPage = m_currentPage;
        const float savedFrac = scrollFraction();
        setZoom(m_zoom * factor);
        scrollToPage(savedPage, savedFrac);
        event->accept();
        return;
    }
    QAbstractScrollArea::wheelEvent(event);
}

void PdfPageCanvas::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && !m_pages.empty()) {
        const int sx = horizontalScrollBar()->value();
        const int sy = verticalScrollBar()->value();
        const QPoint docPt = event->pos() + QPoint(sx, sy);

        m_selPage = -1;
        m_selNormRect = QRectF();
        for (int i = 0; i < static_cast<int>(m_pages.size()); ++i) {
            if (m_pages[static_cast<size_t>(i)].docRect.contains(docPt)) {
                m_selecting = true;
                m_selPage = i;
                m_selStartVp = event->pos();
                m_selEndVp = event->pos();
                break;
            }
        }
        viewport()->update();
    }
    QAbstractScrollArea::mousePressEvent(event);
}

void PdfPageCanvas::mouseMoveEvent(QMouseEvent* event) {
    if (m_selecting && m_selPage >= 0 && m_selPage < static_cast<int>(m_pages.size())) {
        m_selEndVp = event->pos();
        const int sx = horizontalScrollBar()->value();
        const int sy = verticalScrollBar()->value();
        const QRect drawR = m_pages[static_cast<size_t>(m_selPage)].docRect.translated(-sx, -sy);

        QRect selPx = QRect(m_selStartVp, m_selEndVp).normalized().intersected(drawR);
        if (selPx.width() > 3 && selPx.height() > 3 && drawR.width() > 0 && drawR.height() > 0) {
            m_selNormRect = QRectF(
                static_cast<double>(selPx.left() - drawR.left()) / drawR.width(),
                static_cast<double>(selPx.top() - drawR.top()) / drawR.height(),
                static_cast<double>(selPx.width()) / drawR.width(),
                static_cast<double>(selPx.height()) / drawR.height());
        } else {
            m_selNormRect = QRectF();
        }
        viewport()->update();
    }
    QAbstractScrollArea::mouseMoveEvent(event);
}

void PdfPageCanvas::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        m_selecting = false;
    }
    QAbstractScrollArea::mouseReleaseEvent(event);
}

void PdfPageCanvas::keyPressEvent(QKeyEvent* event) {
    if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_C) {
        copySelectionToClipboard();
        event->accept();
        return;
    }
    QAbstractScrollArea::keyPressEvent(event);
}

void PdfPageCanvas::contextMenuEvent(QContextMenuEvent* event) {
    QMenu menu(this);
    if (m_selPage >= 0 && !m_selNormRect.isNull()) {
        menu.addAction("Copy Selected Text (Ctrl+C)", this, &PdfPageCanvas::copySelectionToClipboard);
    }
    if (m_doc && m_currentPage >= 0 && m_currentPage < m_doc->pageCount()) {
        menu.addAction("Copy Entire Current Page Text", this, [this]() {
            QApplication::clipboard()->setText(m_doc->pageText(m_currentPage));
        });
    }
    if (!menu.isEmpty()) menu.addSeparator();
    menu.addAction("Toggle Minimal Interface (Ctrl+H / Esc)", this, &PdfPageCanvas::toggleMinimalModeRequested);
    menu.exec(event->globalPos());
}

void PdfPageCanvas::copySelectionToClipboard() {
    if (!m_doc || m_selPage < 0 || m_selNormRect.isNull()) return;
    QString txt = m_doc->textInNormalizedRect(m_selPage, m_selNormRect, m_rotation);
    if (!txt.isEmpty()) {
        QApplication::clipboard()->setText(txt);
    }
}

// ============================================================================
// PdfReaderTab
// ============================================================================

PdfReaderTab::PdfReaderTab(int64_t docId,
                           const QString& filePath,
                           const QString& title,
                           int initialPage,
                           QWidget* parent)
    : QWidget(parent), m_docId(docId), m_filePath(filePath) {
    Q_UNUSED(title);
    m_doc = std::make_shared<PdfReaderDocument>();
    m_doc->open(filePath.toStdString());

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Collapsible Find-in-Document bar (top overlay when triggered via Ctrl+F)
    m_findBar = new QWidget();
    m_findBar->setVisible(false);
    auto* findLay = new QHBoxLayout(m_findBar);
    findLay->setContentsMargins(8, 4, 8, 4);
    m_findInput = new QLineEdit();
    m_findInput->setPlaceholderText("Find text inside this PDF (Enter for next)...");
    auto* findPrevBtn = new QPushButton("Prev");
    auto* findNextBtn = new QPushButton("Next");
    m_findStatus = new QLabel("");
    auto* closeFindBtn = new QPushButton("Close");
    findLay->addWidget(m_findInput, 1);
    findLay->addWidget(findPrevBtn);
    findLay->addWidget(findNextBtn);
    findLay->addWidget(m_findStatus);
    findLay->addWidget(closeFindBtn);
    root->addWidget(m_findBar);

    // Splitter: Outline/Thumbs drawer + Pure Reading Canvas
    auto* splitter = new QSplitter(Qt::Horizontal);
    m_drawer = new QWidget();
    m_drawer->setMinimumWidth(190);
    m_drawer->setMaximumWidth(320);
    auto* dLay = new QVBoxLayout(m_drawer);
    dLay->setContentsMargins(6, 6, 6, 6);
    dLay->setSpacing(6);

    auto* tabRow = new QHBoxLayout();
    tabRow->setSpacing(4);
    auto* tocTabBtn = new QPushButton("Contents");
    tocTabBtn->setCheckable(true);
    tocTabBtn->setChecked(true);
    auto* pgTabBtn = new QPushButton("Pages");
    pgTabBtn->setCheckable(true);
    tabRow->addWidget(tocTabBtn);
    tabRow->addWidget(pgTabBtn);
    dLay->addLayout(tabRow);

    auto* drawerStack = new QStackedWidget();
    m_outlineTree = new QTreeWidget();
    m_outlineTree->setHeaderHidden(true);
    m_thumbsList = new QListWidget();
    m_thumbsList->setViewMode(QListView::IconMode);
    m_thumbsList->setIconSize(QSize(130, 170));
    m_thumbsList->setGridSize(QSize(156, 200));
    m_thumbsList->setResizeMode(QListView::Adjust);
    drawerStack->addWidget(m_outlineTree);
    drawerStack->addWidget(m_thumbsList);
    dLay->addWidget(drawerStack, 1);

    m_canvas = new PdfPageCanvas();
    m_canvas->setDocument(m_doc);

    splitter->addWidget(m_drawer);
    splitter->addWidget(m_canvas);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({220, 920});
    root->addWidget(splitter, 1);

    // Single-line inline VLC-style bottom control toolbar
    m_controlDeck = new QWidget();
    m_controlDeck->setObjectName("readerToolbar");
    auto* barLay = new QHBoxLayout(m_controlDeck);
    barLay->setContentsMargins(6, 4, 6, 4);
    barLay->setSpacing(4);

    m_prevPageBtn = new QPushButton();
    m_prevPageBtn->setFixedSize(26, 26);
    m_prevPageBtn->setToolTip("Previous Page");
    m_nextPageBtn = new QPushButton();
    m_nextPageBtn->setFixedSize(26, 26);
    m_nextPageBtn->setToolTip("Next Page");

    m_pageSpin = new QSpinBox();
    m_pageSpin->setMinimum(1);
    m_pageSpin->setMaximum(qMax(1, m_doc->pageCount()));
    m_pageSpin->setFixedWidth(56);

    m_pageSlider = new QSlider(Qt::Horizontal);
    m_pageSlider->setMinimum(1);
    m_pageSlider->setMaximum(qMax(1, m_doc->pageCount()));
    m_pageSlider->setValue(1);
    m_pageSlider->setMinimumWidth(90);
    m_pageSlider->setToolTip("Scrub page");

    m_totalLbl = new QLabel(QString("/ %1").arg(qMax(1, m_doc->pageCount())));
    m_totalLbl->setMinimumWidth(36);

    m_drawerBtn = new QPushButton("Outline");
    m_drawerBtn->setCheckable(true);
    m_drawerBtn->setChecked(true);
    m_drawerBtn->setToolTip("Toggle Outline / Pages Drawer");

    m_fitWidthBtn = new QPushButton("Fit W");
    m_fitWidthBtn->setCheckable(true);
    m_fitWidthBtn->setChecked(true);
    m_fitWidthBtn->setToolTip("Fit Width");
    m_fitPageBtn = new QPushButton("Fit P");
    m_fitPageBtn->setToolTip("Fit Page");
    m_rotateBtn  = new QPushButton();
    m_rotateBtn->setFixedSize(26, 26);
    m_rotateBtn->setToolTip("Rotate 90°");
    m_darkPdfBtn = new QPushButton();
    m_darkPdfBtn->setFixedSize(26, 26);
    m_darkPdfBtn->setCheckable(true);
    m_darkPdfBtn->setToolTip("Night Page Mode");
    m_findBtn   = new QPushButton();
    m_findBtn->setFixedSize(26, 26);
    m_findBtn->setToolTip("Find in PDF (Ctrl+F)");
    m_folderBtn = new QPushButton();
    m_folderBtn->setFixedSize(26, 26);
    m_folderBtn->setToolTip("Reveal in Explorer");

    m_zoomOutBtn = new QPushButton();
    m_zoomOutBtn->setFixedSize(24, 26);
    m_zoomOutBtn->setToolTip("Zoom Out");
    m_zoomSlider = new QSlider(Qt::Horizontal);
    m_zoomSlider->setRange(25, 350);
    m_zoomSlider->setValue(100);
    m_zoomSlider->setFixedWidth(74);
    m_zoomSlider->setToolTip("Zoom");
    m_zoomInBtn = new QPushButton();
    m_zoomInBtn->setFixedSize(24, 26);
    m_zoomInBtn->setToolTip("Zoom In");
    m_zoomLbl = new QLabel("100%");
    m_zoomLbl->setFixedWidth(38);
    m_zoomLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    barLay->addWidget(m_prevPageBtn);
    barLay->addWidget(m_nextPageBtn);
    barLay->addWidget(m_pageSpin);
    barLay->addWidget(m_pageSlider, 1);
    barLay->addWidget(m_totalLbl);
    barLay->addSpacing(6);
    barLay->addWidget(m_drawerBtn);
    barLay->addWidget(m_fitWidthBtn);
    barLay->addWidget(m_fitPageBtn);
    barLay->addWidget(m_rotateBtn);
    barLay->addWidget(m_darkPdfBtn);
    barLay->addWidget(m_findBtn);
    barLay->addWidget(m_folderBtn);
    barLay->addSpacing(6);
    barLay->addWidget(m_zoomOutBtn);
    barLay->addWidget(m_zoomSlider);
    barLay->addWidget(m_zoomInBtn);
    barLay->addWidget(m_zoomLbl);
    root->addWidget(m_controlDeck);

    populateOutline();
    if (m_outlineTree->topLevelItemCount() == 0) {
        // Default to Pages thumbnail drawer if PDF has no embedded outline
        pgTabBtn->setChecked(true);
        tocTabBtn->setChecked(false);
        drawerStack->setCurrentIndex(1);
        populatePageThumbnails();
    }

    connect(tocTabBtn, &QPushButton::clicked, this, [tocTabBtn, pgTabBtn, drawerStack]() {
        tocTabBtn->setChecked(true);
        pgTabBtn->setChecked(false);
        drawerStack->setCurrentIndex(0);
    });
    connect(pgTabBtn, &QPushButton::clicked, this, [this, tocTabBtn, pgTabBtn, drawerStack]() {
        pgTabBtn->setChecked(true);
        tocTabBtn->setChecked(false);
        drawerStack->setCurrentIndex(1);
        if (m_thumbsList->count() == 0) populatePageThumbnails();
    });

    connect(m_drawerBtn, &QPushButton::toggled, m_drawer, &QWidget::setVisible);
    connect(m_prevPageBtn, &QPushButton::clicked, this, [this]() {
        m_canvas->scrollToPage(qMax(0, m_canvas->currentPage() - 1));
    });
    connect(m_nextPageBtn, &QPushButton::clicked, this, [this]() {
        m_canvas->scrollToPage(m_canvas->currentPage() + 1);
    });
    connect(m_pageSpin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int val) {
        if (val - 1 != m_canvas->currentPage()) {
            m_canvas->scrollToPage(val - 1);
        }
    });
    connect(m_pageSlider, &QSlider::valueChanged, this, [this](int val) {
        if (val - 1 != m_canvas->currentPage()) {
            m_canvas->scrollToPage(val - 1);
        }
    });
    connect(m_zoomSlider, &QSlider::valueChanged, this, [this](int pct) {
        const double target = pct / 100.0;
        if (std::abs(target - m_canvas->zoom()) > 0.02) {
            m_fitWidthBtn->setChecked(false);
            m_canvas->setZoom(target);
        }
    });

    connect(m_zoomInBtn, &QPushButton::clicked, this, [this]() {
        m_fitWidthBtn->setChecked(false);
        m_canvas->setZoom(m_canvas->zoom() * 1.15);
    });
    connect(m_zoomOutBtn, &QPushButton::clicked, this, [this]() {
        m_fitWidthBtn->setChecked(false);
        m_canvas->setZoom(m_canvas->zoom() * 0.87);
    });
    connect(m_fitWidthBtn, &QPushButton::clicked, this, [this](bool on) {
        if (on) m_canvas->setFitMode(FitMode::FitWidth);
    });
    connect(m_fitPageBtn, &QPushButton::clicked, this, [this]() {
        m_fitWidthBtn->setChecked(false);
        m_canvas->setFitMode(FitMode::FitPage);
    });
    connect(m_rotateBtn, &QPushButton::clicked, this, [this]() {
        m_canvas->setRotation(m_canvas->rotation() + 1);
    });
    connect(m_darkPdfBtn, &QPushButton::toggled, m_canvas, &PdfPageCanvas::setDarkInvert);
    connect(m_folderBtn, &QPushButton::clicked, this, [this]() {
        emit revealInExplorerRequested(m_filePath);
    });

    connect(m_findBtn, &QPushButton::clicked, this, &PdfReaderTab::focusFindBar);
    connect(closeFindBtn, &QPushButton::clicked, this, [this]() {
        m_findBar->setVisible(false);
        m_canvas->setSearchQuery(QString());
        m_canvas->setFocus();
    });
    connect(m_findInput, &QLineEdit::textChanged, this, [this](const QString& q) {
        m_matchPages.clear();
        m_matchCursor = -1;
        m_canvas->setSearchQuery(q.trimmed());
        if (q.trimmed().size() >= 2 && m_doc && m_doc->isOpen()) {
            m_matchPages = m_doc->findPagesContaining(q.trimmed());
            m_findStatus->setText(m_matchPages.empty()
                                      ? "0 pages"
                                      : QString("%1 pages matched").arg(m_matchPages.size()));
            if (!m_matchPages.empty()) {
                m_matchCursor = 0;
                m_canvas->scrollToPage(m_matchPages[0]);
            }
        } else {
            m_findStatus->setText("");
        }
    });
    connect(m_findInput, &QLineEdit::returnPressed, this, [this]() { runSearchNext(true); });
    connect(findNextBtn, &QPushButton::clicked, this, [this]() { runSearchNext(true); });
    connect(findPrevBtn, &QPushButton::clicked, this, [this]() { runSearchNext(false); });

    connect(m_outlineTree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int) {
        int page = item->data(0, Qt::UserRole).toInt();
        if (page >= 0) m_canvas->scrollToPage(page);
    });
    connect(m_thumbsList, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        int page = item->data(Qt::UserRole).toInt();
        if (page >= 0) m_canvas->scrollToPage(page);
    });

    connect(m_canvas, &PdfPageCanvas::currentPageChanged, this, [this](int pageIdx, int) {
        m_pageSpin->blockSignals(true);
        m_pageSpin->setValue(pageIdx + 1);
        m_pageSpin->blockSignals(false);
        m_pageSlider->blockSignals(true);
        m_pageSlider->setValue(pageIdx + 1);
        m_pageSlider->blockSignals(false);
        emit readingProgressChanged(m_docId, pageIdx, m_canvas->scrollFraction());
    });
    connect(m_canvas, &PdfPageCanvas::zoomChanged, this, [this](double z) {
        const int pct = static_cast<int>(std::lround(z * 100.0));
        m_zoomLbl->setText(QString("%1%").arg(pct));
        m_zoomSlider->blockSignals(true);
        m_zoomSlider->setValue(qBound(25, pct, 350));
        m_zoomSlider->blockSignals(false);
    });
    connect(m_canvas, &PdfPageCanvas::toggleMinimalModeRequested, this, &PdfReaderTab::toggleMinimalModeRequested);

    refreshTheme();

    if (initialPage > 0) {
        QTimer::singleShot(40, this, [this, initialPage]() {
            m_canvas->scrollToPage(initialPage);
        });
    }
}

PdfReaderTab::~PdfReaderTab() {
    emit readingProgressChanged(m_docId, currentPage(), scrollFraction());
}

int PdfReaderTab::currentPage() const noexcept {
    return m_canvas ? m_canvas->currentPage() : 0;
}

float PdfReaderTab::scrollFraction() const noexcept {
    return m_canvas ? m_canvas->scrollFraction() : 0.0f;
}

void PdfReaderTab::focusFindBar() {
    m_findBar->setVisible(true);
    m_findInput->setFocus();
    m_findInput->selectAll();
}

void PdfReaderTab::setMinimalMode(bool minimal) {
    if (m_minimalMode == minimal) return;
    m_minimalMode = minimal;
    if (minimal) {
        m_drawerWasVis = m_drawer->isVisible();
        m_drawer->setVisible(false);
        m_controlDeck->setVisible(false);
    } else {
        m_drawer->setVisible(m_drawerWasVis);
        m_drawerBtn->setChecked(m_drawerWasVis);
        m_controlDeck->setVisible(true);
    }
}

void PdfReaderTab::refreshTheme() {
    const ThemeColors& t = currentTheme();
    m_drawerBtn->setIcon(vectorIcon(IconId::Outline, t.textSecondary, 15));
    m_prevPageBtn->setIcon(vectorIcon(IconId::ChevronLeft, t.textPrimary, 15));
    m_nextPageBtn->setIcon(vectorIcon(IconId::ChevronRight, t.textPrimary, 15));
    m_zoomOutBtn->setIcon(vectorIcon(IconId::ZoomOut, t.textPrimary, 15));
    m_zoomInBtn->setIcon(vectorIcon(IconId::ZoomIn, t.textPrimary, 15));
    m_fitWidthBtn->setIcon(vectorIcon(IconId::FitWidth, t.textPrimary, 15));
    m_fitPageBtn->setIcon(vectorIcon(IconId::FitPage, t.textPrimary, 15));
    m_rotateBtn->setIcon(vectorIcon(IconId::RotateCw, t.textSecondary, 15));
    m_darkPdfBtn->setIcon(vectorIcon(IconId::Moon, t.textSecondary, 15));
    m_findBtn->setIcon(vectorIcon(IconId::Search, t.textSecondary, 15));
    m_folderBtn->setIcon(vectorIcon(IconId::Folder, t.textSecondary, 15));

    if (auto* bar = findChild<QWidget*>("readerToolbar")) {
        bar->setStyleSheet(QString("#readerToolbar { background: %1; border-top: 1px solid %2; }")
                               .arg(t.sidebarBg.name(), t.border.name()));
    }
    m_drawer->setStyleSheet(QString("background: %1; border-right: 1px solid %2;")
                                .arg(t.sidebarBg.name(), t.border.name()));
    m_findBar->setStyleSheet(QString("background: %1; border-bottom: 1px solid %2;")
                                 .arg(t.sidebarBg.name(), t.border.name()));
    m_canvas->viewport()->update();
}

void PdfReaderTab::populateOutline() {
    m_outlineTree->clear();
    if (!m_doc || !m_doc->isOpen()) return;
    auto items = m_doc->bookmarks();
    std::function<void(const std::vector<PdfBookmarkItem>&, QTreeWidgetItem*)> addItems =
        [&](const std::vector<PdfBookmarkItem>& list, QTreeWidgetItem* parent) {
            for (const auto& bm : list) {
                auto* node = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_outlineTree);
                node->setText(0, bm.title.isEmpty() ? "(Untitled)" : bm.title);
                node->setData(0, Qt::UserRole, bm.pageIndex);
                addItems(bm.children, node);
            }
        };
    addItems(items, nullptr);
    m_outlineTree->expandToDepth(0);
}

void PdfReaderTab::populatePageThumbnails() {
    m_thumbsList->clear();
    if (!m_doc || !m_doc->isOpen()) return;
    const int cap = qMin(m_doc->pageCount(), 120);
    m_nextThumbPage = 0;

    // Instant non-blocking placeholder items (0 ms tab open!)
    QPixmap blank(110, 145);
    blank.fill(QColor("#242934"));
    const QIcon placeholder(blank);
    for (int i = 0; i < cap; ++i) {
        auto* it = new QListWidgetItem(placeholder, QString("Page %1").arg(i + 1));
        it->setData(Qt::UserRole, i);
        m_thumbsList->addItem(it);
    }

    if (!m_thumbTimer) {
        m_thumbTimer = new QTimer(this);
        m_thumbTimer->setInterval(18);
        connect(m_thumbTimer, &QTimer::timeout, this, [this]() {
            if (!m_doc || !m_doc->isOpen() || m_nextThumbPage >= m_thumbsList->count()) {
                m_thumbTimer->stop();
                return;
            }
            // Render 2 thumbnails per 18ms idle tick so UI stays locked at 60 FPS
            for (int step = 0; step < 2 && m_nextThumbPage < m_thumbsList->count(); ++step) {
                const int pg = m_nextThumbPage++;
                QSizeF pts = m_doc->pageSizePoints(pg);
                double ratio = pts.height() > 1.0 ? pts.width() / pts.height() : 0.707;
                int w = 130;
                int h = qBound(60, static_cast<int>(w / ratio), 185);
                QImage img = m_doc->renderPage(pg, w, h, 0, false);
                if (!img.isNull()) {
                    if (auto* item = m_thumbsList->item(pg)) {
                        item->setIcon(QIcon(QPixmap::fromImage(img)));
                    }
                }
            }
        });
    }
    m_thumbTimer->start();
}

void PdfReaderTab::runSearchNext(bool forward) {
    if (m_matchPages.empty()) return;
    if (forward) {
        m_matchCursor = (m_matchCursor + 1) % static_cast<int>(m_matchPages.size());
    } else {
        m_matchCursor = (m_matchCursor - 1 + static_cast<int>(m_matchPages.size())) %
                        static_cast<int>(m_matchPages.size());
    }
    const int pg = m_matchPages[static_cast<size_t>(m_matchCursor)];
    m_canvas->scrollToPage(pg);
    m_findStatus->setText(QString("Match %1/%2 (p.%3)")
                              .arg(m_matchCursor + 1)
                              .arg(m_matchPages.size())
                              .arg(pg + 1));
}

} // namespace folio::ui
