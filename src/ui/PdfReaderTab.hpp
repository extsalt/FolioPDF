#pragma once

#include "core/PdfEngine.hpp"

#include <QAbstractScrollArea>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QTreeWidget>
#include <QWidget>

#include <deque>
#include <memory>
#include <unordered_map>
#include <vector>

namespace folio::ui {

enum class FitMode {
    CustomZoom,
    FitWidth,
    FitPage
};

class PdfPageCanvas : public QAbstractScrollArea {
    Q_OBJECT
public:
    explicit PdfPageCanvas(QWidget* parent = nullptr);

    void setDocument(std::shared_ptr<PdfReaderDocument> doc);
    void setZoom(double zoom);
    void setFitMode(FitMode mode);
    void setRotation(int quarterTurns);
    void setDarkInvert(bool enabled);
    void setSearchQuery(const QString& query);

    double zoom() const noexcept { return m_zoom; }
    FitMode fitMode() const noexcept { return m_fitMode; }
    int rotation() const noexcept { return m_rotation; }
    bool darkInvert() const noexcept { return m_darkInvert; }
    int currentPage() const noexcept { return m_currentPage; }
    float scrollFraction() const noexcept;

    void scrollToPage(int pageIndex, float extraFrac = 0.0f);
    void invalidateCache();
    void preRenderAdjacent();

signals:
    void currentPageChanged(int pageIndex, int totalPages);
    void zoomChanged(double newZoom);
    void toggleMinimalModeRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    struct PageLayout {
        QSizeF basePts;
        QRect  docRect; // Position in virtual document space
    };

    void rebuildLayout();
    void updateScrollBars();
    void updateCurrentPageFromScroll();
    QImage getOrRenderPage(int pageIndex, const QSize& pxSize);
    void copySelectionToClipboard();

    std::shared_ptr<PdfReaderDocument> m_doc;
    std::vector<PageLayout> m_pages;
    int     m_totalDocHeight = 0;
    int     m_maxDocWidth    = 0;
    double  m_zoom           = 1.25;
    FitMode m_fitMode        = FitMode::FitWidth;
    int     m_rotation       = 0;
    bool    m_darkInvert     = false;
    int     m_currentPage    = 0;

    // Bounded LRU page image cache (max 8 pages to keep RAM tiny)
    struct CachedPage {
        QSize  size;
        int    rotation = 0;
        bool   inverted = false;
        QImage image;
    };
    std::unordered_map<int, CachedPage> m_cache;
    std::deque<int>                     m_lruOrder;

    // In-document search highlights
    QString m_searchQuery;
    std::unordered_map<int, std::vector<QRectF>> m_searchHitsCache;

    // Drag-box text selection on a page
    bool   m_selecting    = false;
    int    m_selPage      = -1;
    QPoint m_selStartVp;
    QPoint m_selEndVp;
    QRectF m_selNormRect;
};

class PdfReaderTab : public QWidget {
    Q_OBJECT
public:
    explicit PdfReaderTab(int64_t docId,
                          const QString& filePath,
                          const QString& title,
                          int initialPage = 0,
                          QWidget* parent = nullptr);
    ~PdfReaderTab() override;

    int64_t docId() const noexcept { return m_docId; }
    QString filePath() const noexcept { return m_filePath; }
    int     currentPage() const noexcept;
    float   scrollFraction() const noexcept;

    void focusFindBar();
    void refreshTheme();
    void setMinimalMode(bool minimal);

signals:
    void readingProgressChanged(int64_t docId, int pageIndex, float scrollFrac);
    void revealInExplorerRequested(const QString& path);
    void toggleMinimalModeRequested();

private:
    void populateOutline();
    void populatePageThumbnails();
    void runSearchNext(bool forward);

    int64_t m_docId = 0;
    QString m_filePath;
    std::shared_ptr<PdfReaderDocument> m_doc;

    PdfPageCanvas* m_canvas       = nullptr;
    QWidget*       m_controlDeck  = nullptr;
    QWidget*       m_drawer       = nullptr;
    bool           m_minimalMode  = false;
    bool           m_drawerWasVis = true;
    QTreeWidget*   m_outlineTree  = nullptr;
    QListWidget*   m_thumbsList   = nullptr;
    QSpinBox*      m_pageSpin     = nullptr;
    QSlider*       m_pageSlider   = nullptr;
    QSlider*       m_zoomSlider   = nullptr;
    QLabel*        m_totalLbl     = nullptr;
    QLabel*        m_zoomLbl      = nullptr;
    QWidget*       m_findBar      = nullptr;
    QLineEdit*     m_findInput    = nullptr;
    QLabel*        m_findStatus   = nullptr;
    QPushButton*   m_drawerBtn    = nullptr;
    QPushButton*   m_prevPageBtn  = nullptr;
    QPushButton*   m_nextPageBtn  = nullptr;
    QPushButton*   m_zoomOutBtn   = nullptr;
    QPushButton*   m_zoomInBtn    = nullptr;
    QPushButton*   m_fitPageBtn   = nullptr;
    QPushButton*   m_rotateBtn    = nullptr;
    QPushButton*   m_findBtn      = nullptr;
    QPushButton*   m_folderBtn    = nullptr;
    QPushButton*   m_darkPdfBtn   = nullptr;
    QPushButton*   m_fitWidthBtn  = nullptr;
    QTimer*        m_thumbTimer   = nullptr;
    int            m_nextThumbPage = 0;

    std::vector<int> m_matchPages;
    int              m_matchCursor = -1;
};

} // namespace folio::ui
