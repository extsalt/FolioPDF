#pragma once

#include "core/LibraryController.hpp"
#include "ui/LibraryModel.hpp"
#include "ui/PdfCardDelegate.hpp"

#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QMainWindow>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSlider>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTableView>
#include <QTimer>

namespace folio::ui {

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr,
                        const QString& customDataDir = QString(),
                        bool autoScanIfEmpty = true);
    ~MainWindow() override;

    bool isMinimalMode() const noexcept { return m_minimalMode; }

protected:
    void closeEvent(QCloseEvent* event) override;

private slots:
    void runSearch();
    void onCatalogReloaded();
    void onScanProgress(const folio::IndexStats& st);
    void onScanFinished(const folio::IndexStats& st);
    void onSelectionChanged();
    void openSelectedInReader();
    void openQuickPeek();
    void revealInExplorer(const QString& filePath);
    void scanCustomFolder();
    void openExternalPdf();
    void toggleDarkLightTheme();
    void toggleMinimalMode();

private:
    void buildMenuBar();
    void buildUi();
    void setupShortcuts();
    void refreshSidebarFacets();
    void refreshInspector(int64_t docId, const QString& snippet = QString());
    void openDocumentTab(int64_t docId);
    void showLibraryContextMenu(const QPoint& globalPos);
    void updateThemeStyles();
    void updateStatusSummary(const SearchExecutionResult* lastRes = nullptr);

    LibraryController* m_ctrl = nullptr;
    LibraryModel*      m_model = nullptr;
    PdfCardDelegate*   m_cardDelegate = nullptr;

    SearchFilter       m_filter;
    QTimer             m_searchDebounce;
    int64_t            m_inspectedDocId = 0;

    // Top bar
    QWidget*     m_topBar        = nullptr;
    QLabel*      m_searchIconLbl = nullptr;
    QLineEdit*   m_searchInput   = nullptr;
    QLabel*      m_queryBadge    = nullptr;
    QPushButton* m_gridBtn       = nullptr;
    QPushButton* m_tableBtn      = nullptr;
    QSlider*     m_cardZoom      = nullptr;
    QComboBox*   m_sortCombo     = nullptr;
    QPushButton* m_scanBtn       = nullptr;
    QPushButton* m_themeBtn      = nullptr;
    QAction*     m_minimalAct    = nullptr;
    QAction*     m_inspAct       = nullptr;
    QAction*     m_sidebarAct    = nullptr;
    QAction*     m_statusAct     = nullptr;
    bool         m_minimalMode   = false;

    // Left sidebar
    QWidget*      m_sidebar        = nullptr;
    QListWidget*  m_collectionsList = nullptr;
    QListWidget*  m_tagsList       = nullptr;
    QListWidget*  m_foldersList    = nullptr;

    // Center tabs + views
    QTabWidget*     m_tabs         = nullptr;
    QStackedWidget* m_libraryStack = nullptr;
    QWidget*        m_emptyHero    = nullptr;
    QListView*      m_gridView     = nullptr;
    QTableView*     m_tableView    = nullptr;

    // Right inspector
    QWidget*        m_inspector    = nullptr;
    QLabel*         m_inspCover    = nullptr;
    QLabel*         m_inspTitle    = nullptr;
    QLabel*         m_inspSubtitle = nullptr;
    QLabel*         m_inspMeta     = nullptr;
    QLabel*         m_inspSnippet  = nullptr;
    QLineEdit*      m_inspTags     = nullptr;
    QPlainTextEdit* m_inspNotes    = nullptr;
    QPushButton*    m_inspStarBtn  = nullptr;
    QPushButton*    m_inspOpenBtn  = nullptr;
    QPushButton*    m_inspRevealBtn = nullptr;

    // Status bar
    QLabel*       m_statusLeft     = nullptr;
    QProgressBar* m_statusProgress = nullptr;
    QLabel*       m_statusRight    = nullptr;
};

} // namespace folio::ui
