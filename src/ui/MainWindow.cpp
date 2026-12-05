#include "ui/MainWindow.hpp"
#include "core/SimdKernels.hpp"
#include "ui/Icons.hpp"
#include "ui/PdfReaderTab.hpp"
#include "ui/QuickPeekDialog.hpp"
#include "ui/Theme.hpp"

#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QProcess>
#include <QScrollArea>
#include <QShortcut>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace folio::ui {

MainWindow::MainWindow(QWidget* parent, const QString& customDataDir, bool autoScanIfEmpty)
    : QMainWindow(parent) {
    setWindowTitle("FolioPDF — Ultra-Fast PDF Library & Reader");
    resize(1440, 880);
    setMinimumSize(960, 620);

    m_ctrl = new LibraryController(this);
    m_ctrl->initialize(customDataDir);

    m_model = new LibraryModel(m_ctrl, this);
    m_cardDelegate = new PdfCardDelegate(this);

    buildMenuBar();
    buildUi();
    setupShortcuts();
    updateThemeStyles();

    m_searchDebounce.setSingleShot(true);
    m_searchDebounce.setInterval(45); // Ultra-snappy type-ahead
    connect(&m_searchDebounce, &QTimer::timeout, this, &MainWindow::runSearch);

    connect(m_ctrl, &LibraryController::catalogReloaded, this, &MainWindow::onCatalogReloaded);
    connect(m_ctrl, &LibraryController::scanProgressChanged, this, &MainWindow::onScanProgress);
    connect(m_ctrl, &LibraryController::scanFinished, this, &MainWindow::onScanFinished);
    connect(m_ctrl, &LibraryController::documentUpdated, this, [this](int64_t docId) {
        if (docId == m_inspectedDocId) refreshInspector(docId);
    });

    onCatalogReloaded();

    // If first run (empty library), automatically kick off a fast machine scan after window paints
    if (autoScanIfEmpty && m_ctrl->entries().empty()) {
        QTimer::singleShot(350, this, [this]() {
            m_ctrl->startScan({}, true);
        });
    }
}

MainWindow::~MainWindow() = default;

void MainWindow::closeEvent(QCloseEvent* event) {
    m_ctrl->shutdown();
    QMainWindow::closeEvent(event);
}

void MainWindow::buildMenuBar() {
    auto* mb = menuBar();

    auto addWinAction = [&](QMenu* menu, const QString& text, const QString& seq, auto slotFn) -> QAction* {
        auto* act = new QAction(text, this);
        if (!seq.isEmpty()) {
            act->setShortcut(QKeySequence(seq));
            act->setShortcutContext(Qt::ApplicationShortcut);
            this->addAction(act);
        }
        connect(act, &QAction::triggered, this, slotFn);
        menu->addAction(act);
        return act;
    };

    // File (analogous to VLC "Media")
    auto* fileMenu = mb->addMenu("&File");
    addWinAction(fileMenu, "Open PDF...", "Ctrl+O", &MainWindow::openExternalPdf);
    fileMenu->addSeparator();
    addWinAction(fileMenu, "Scan Entire Machine", "F5", [this]() {
        m_ctrl->startScan({}, true);
    });
    fileMenu->addAction("Scan Folder...", this, &MainWindow::scanCustomFolder);
    fileMenu->addAction("Stop Active Scan", this, [this]() { m_ctrl->stopScan(); });
    fileMenu->addSeparator();
    fileMenu->addAction("Prune Missing Files", this, [this]() { m_ctrl->pruneMissingFiles(); });
    fileMenu->addSeparator();
    addWinAction(fileMenu, "Exit", "Ctrl+Q", &QWidget::close);

    // Library (analogous to VLC "Playlist")
    auto* libMenu = mb->addMenu("&Library");
    auto addScope = [&](const QString& name, SmartCollection c) {
        libMenu->addAction(name, this, [this, c]() {
            m_filter.collection = c;
            m_filter.folderPrefix.clear();
            m_filter.tagFilter.clear();
            m_tabs->setCurrentIndex(0);
            runSearch();
        });
    };
    addScope("All PDFs", SmartCollection::AllDocuments);
    addScope("Recent", SmartCollection::Recent);
    addScope("Starred", SmartCollection::Starred);
    addScope("In Progress", SmartCollection::InProgress);
    addScope("Unread", SmartCollection::Unread);
    addScope("Large (>10 MB)", SmartCollection::LargeFiles);
    addScope("Quick Reads (≤15p)", SmartCollection::QuickReads);
    libMenu->addSeparator();
    addWinAction(libMenu, "Focus Filter Bar", "Ctrl+K", [this]() {
        if (m_minimalMode) toggleMinimalMode();
        m_tabs->setCurrentIndex(0);
        m_searchInput->setFocus();
        m_searchInput->selectAll();
    });

    // View
    auto* viewMenu = mb->addMenu("&View");
    addWinAction(viewMenu, "Cover Grid", "Ctrl+1", [this]() {
        m_tabs->setCurrentIndex(0);
        m_gridBtn->click();
    });
    addWinAction(viewMenu, "Playlist Table", "Ctrl+2", [this]() {
        m_tabs->setCurrentIndex(0);
        m_tableBtn->click();
    });
    viewMenu->addSeparator();
    m_sidebarAct = addWinAction(viewMenu, "Sidebar Dock", "Ctrl+B", [this](bool on) {
        if (m_minimalMode) return;
        m_sidebar->setVisible(on);
    });
    m_sidebarAct->setCheckable(true);
    m_sidebarAct->setChecked(true);
    m_inspAct = addWinAction(viewMenu, "Inspector Dock", "Ctrl+I", [this](bool on) {
        if (m_minimalMode) return;
        m_inspector->setVisible(on);
    });
    m_inspAct->setCheckable(true);
    m_inspAct->setChecked(false);
    m_statusAct = viewMenu->addAction("Status Bar", this, [this](bool on) {
        if (m_minimalMode) return;
        statusBar()->setVisible(on);
    });
    m_statusAct->setCheckable(true);
    m_statusAct->setChecked(true);
    viewMenu->addSeparator();
    m_minimalAct = addWinAction(viewMenu, "Minimal Interface", "Ctrl+H", &MainWindow::toggleMinimalMode);
    m_minimalAct->setCheckable(true);
    m_minimalAct->setChecked(false);
    addWinAction(viewMenu, "Toggle Fullscreen", "F11", [this]() {
        isFullScreen() ? showNormal() : showFullScreen();
    });
    addWinAction(viewMenu, "Switch Dark / Classic Light", "Ctrl+Shift+T", &MainWindow::toggleDarkLightTheme);

    // Document
    auto* docMenu = mb->addMenu("&Document");
    docMenu->addAction("Open in Reader", this, &MainWindow::openSelectedInReader);
    docMenu->addAction("Quick Peek", this, &MainWindow::openQuickPeek);
    docMenu->addSeparator();
    docMenu->addAction("Toggle Star", this, [this]() {
        if (m_inspectedDocId > 0) m_ctrl->toggleStar(m_inspectedDocId);
    });
    docMenu->addAction("Reveal in Explorer", this, [this]() {
        if (auto d = m_ctrl->getDetails(m_inspectedDocId)) {
            revealInExplorer(QString::fromStdString(d->path));
        }
    });

    // Reader
    auto* readerMenu = mb->addMenu("&Reader");
    readerMenu->addAction("Find in PDF", this, [this]() {
        if (auto* r = qobject_cast<PdfReaderTab*>(m_tabs->currentWidget())) {
            r->focusFindBar();
        }
    });
    addWinAction(readerMenu, "Close Active Tab", "Ctrl+W", [this]() {
        int idx = m_tabs->currentIndex();
        if (idx > 0) {
            QWidget* w = m_tabs->widget(idx);
            m_tabs->removeTab(idx);
            w->deleteLater();
        }
    });

    // Help
    auto* helpMenu = mb->addMenu("&Help");
    helpMenu->addAction("Keyboard Shortcuts & Search Syntax", this, [this]() {
        QMessageBox::information(this, "FolioPDF — Shortcuts & Search Syntax",
            "<b>Navigation</b><br>"
            "Ctrl+K — Focus filter/search bar<br>"
            "Space — Quick Peek modal<br>"
            "Enter — Open selected PDF in Reader<br>"
            "Ctrl+1 / Ctrl+2 — Cover Grid / Playlist Table<br>"
            "Ctrl+H — Minimal Interface (hide all chrome)<br>"
            "Ctrl+B / Ctrl+I — Toggle Sidebar / Inspector<br>"
            "F5 — Scan entire machine<br>"
            "F11 — Fullscreen<br>"
            "Ctrl+Shift+T — Switch Dark / Classic Light<br><br>"
            "<b>Search Operators</b><br>"
            "folder:downloads &nbsp; author:knuth &nbsp; tag:ml<br>"
            "size:&gt;10mb &nbsp; pages:10..50 &nbsp; starred &nbsp; unread &nbsp; \"exact phrase\"");
    });
    helpMenu->addAction("About FolioPDF", this, [this]() {
        const auto cpu = simd::cpuFeatures();
        QMessageBox::about(this, "About FolioPDF",
            QString("<b>FolioPDF 1.0</b><br>"
                    "Utilitarian C++20 / Qt 6 / PDFium / SQLite FTS5 PDF Library & Reader.<br><br>"
                    "Active x86-64 Assembly SIMD: <b>%1</b>")
                .arg(cpu.avx2 ? "AVX2 + SSE4.2" : (cpu.sse42 ? "SSE4.2" : "Scalar")));
    });
}

void MainWindow::buildUi() {
    auto* central = new QWidget(this);
    auto* root = new QVBoxLayout(central);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    setCentralWidget(central);

    // ------------------------------------------------------------------------
    // Minimal Top Control Strip
    // ------------------------------------------------------------------------
    m_topBar = new QWidget();
    m_topBar->setObjectName("topBar");
    auto* topLay = new QHBoxLayout(m_topBar);
    topLay->setContentsMargins(6, 4, 6, 4);
    topLay->setSpacing(6);

    auto* searchCapsule = new QWidget();
    searchCapsule->setObjectName("searchCapsule");
    searchCapsule->setMinimumHeight(26);
    auto* scCapLay = new QHBoxLayout(searchCapsule);
    scCapLay->setContentsMargins(6, 0, 6, 0);
    scCapLay->setSpacing(5);

    m_searchIconLbl = new QLabel();
    m_searchIconLbl->setFixedSize(14, 14);

    m_searchInput = new QLineEdit();
    m_searchInput->setObjectName("cmdSearchEdit");
    m_searchInput->setPlaceholderText("Filter PDFs (Ctrl+K) — filename, title, text, folder:downloads, size:>5mb...");
    m_searchInput->setClearButtonEnabled(true);

    m_queryBadge = new QLabel("0 PDFs");
    m_queryBadge->setObjectName("queryBadge");

    scCapLay->addWidget(m_searchIconLbl);
    scCapLay->addWidget(m_searchInput, 1);
    scCapLay->addWidget(m_queryBadge);

    auto* viewCapsule = new QWidget();
    viewCapsule->setObjectName("segmentedCapsule");
    auto* vcLay = new QHBoxLayout(viewCapsule);
    vcLay->setContentsMargins(1, 1, 1, 1);
    vcLay->setSpacing(1);

    m_gridBtn = new QPushButton("Grid");
    m_gridBtn->setCheckable(true);
    m_gridBtn->setChecked(true);
    m_tableBtn = new QPushButton("List");
    m_tableBtn->setCheckable(true);
    vcLay->addWidget(m_gridBtn);
    vcLay->addWidget(m_tableBtn);

    m_cardZoom = new QSlider(Qt::Horizontal);
    m_cardZoom->setRange(150, 290);
    m_cardZoom->setValue(200);
    m_cardZoom->setFixedWidth(74);
    m_cardZoom->setToolTip("Cover size");

    m_sortCombo = new QComboBox();
    m_sortCombo->addItem("Modified", static_cast<int>(SortField::ModifiedDesc));
    m_sortCombo->addItem("Relevance", static_cast<int>(SortField::Relevance));
    m_sortCombo->addItem("Title", static_cast<int>(SortField::Name));
    m_sortCombo->addItem("Size", static_cast<int>(SortField::SizeDesc));
    m_sortCombo->addItem("Pages", static_cast<int>(SortField::PagesDesc));
    m_sortCombo->addItem("Last Read", static_cast<int>(SortField::LastOpenedDesc));

    m_scanBtn = new QPushButton("Scan");
    m_scanBtn->setObjectName("primaryBtn");
    m_scanBtn->setToolTip("Scan entire machine for PDFs (F5)");
    m_themeBtn = new QPushButton();
    m_themeBtn->setObjectName("ghostBtn");
    m_themeBtn->setToolTip("Switch Dark / Classic Light Theme (Ctrl+Shift+T)");

    topLay->addWidget(searchCapsule, 1);
    topLay->addWidget(viewCapsule);
    topLay->addWidget(m_cardZoom);
    topLay->addWidget(m_sortCombo);
    topLay->addWidget(m_scanBtn);
    topLay->addWidget(m_themeBtn);
    root->addWidget(m_topBar);

    // ------------------------------------------------------------------------
    // Main Horizontal Splitter (Sidebar | Center Tabs | Inspector)
    // ------------------------------------------------------------------------
    auto* mainSplit = new QSplitter(Qt::Horizontal);

    // Left Sidebar (lean, single-purpose navigation)
    m_sidebar = new QWidget();
    m_sidebar->setObjectName("sidebarPanel");
    m_sidebar->setMinimumWidth(175);
    m_sidebar->setMaximumWidth(250);
    auto* sbLay = new QVBoxLayout(m_sidebar);
    sbLay->setContentsMargins(6, 8, 6, 6);
    sbLay->setSpacing(6);

    auto addSectionTitle = [&](const QString& text) {
        auto* lbl = new QLabel(text);
        lbl->setObjectName("sectionTitle");
        sbLay->addWidget(lbl);
    };

    addSectionTitle("LIBRARY");
    m_collectionsList = new QListWidget();
    m_collectionsList->setIconSize(QSize(14, 14));
    m_collectionsList->setMaximumHeight(200);
    auto addColl = [&](const QString& label, SmartCollection c, IconId icon) {
        auto* it = new QListWidgetItem(label);
        it->setData(Qt::UserRole, static_cast<int>(c));
        it->setData(Qt::UserRole + 1, static_cast<int>(icon));
        m_collectionsList->addItem(it);
    };
    addColl("All PDFs", SmartCollection::AllDocuments, IconId::Library);
    addColl("Recent", SmartCollection::Recent, IconId::Clock);
    addColl("Starred", SmartCollection::Starred, IconId::StarOutline);
    addColl("In Progress", SmartCollection::InProgress, IconId::BookOpen);
    addColl("Unread", SmartCollection::Unread, IconId::Inbox);
    addColl("Large (>10 MB)", SmartCollection::LargeFiles, IconId::Layers);
    addColl("Quick Reads (≤15p)", SmartCollection::QuickReads, IconId::Zap);
    m_collectionsList->setCurrentRow(0);
    sbLay->addWidget(m_collectionsList);

    addSectionTitle("TAGS");
    m_tagsList = new QListWidget();
    m_tagsList->setIconSize(QSize(13, 13));
    m_tagsList->setMaximumHeight(120);
    sbLay->addWidget(m_tagsList);

    addSectionTitle("FOLDERS");
    m_foldersList = new QListWidget();
    m_foldersList->setIconSize(QSize(13, 13));
    sbLay->addWidget(m_foldersList, 1);

    mainSplit->addWidget(m_sidebar);

    // Center Workspace Tabs (Tab 0 = Library, Tabs 1+ = Opened PDFs)
    m_tabs = new QTabWidget();
    m_tabs->setTabsClosable(true);
    m_tabs->setMovable(true);

    auto* libPage = new QWidget();
    auto* libLay = new QVBoxLayout(libPage);
    libLay->setContentsMargins(0, 0, 0, 0);
    m_libraryStack = new QStackedWidget();

    // Empty onboarding hero
    m_emptyHero = new QWidget();
    auto* heroLay = new QVBoxLayout(m_emptyHero);
    heroLay->setAlignment(Qt::AlignCenter);
    heroLay->setSpacing(14);
    auto* heroLogo = new QLabel();
    heroLogo->setPixmap(vectorPixmap(IconId::BrandLogo, Qt::white, 64));
    heroLogo->setAlignment(Qt::AlignCenter);
    auto* heroTitle = new QLabel("Your Instant PDF Library");
    QFont hf = heroTitle->font();
    hf.setPointSize(22);
    hf.setBold(true);
    heroTitle->setFont(hf);
    heroTitle->setAlignment(Qt::AlignCenter);
    auto* heroSub = new QLabel(
        "Scan your entire machine once to index every PDF, generate crisp cover thumbnails,\n"
        "and search filenames, metadata, and page text in sub-millisecond time.");
    heroSub->setObjectName("heroSub");
    heroSub->setAlignment(Qt::AlignCenter);
    auto* heroBtnRow = new QHBoxLayout();
    heroBtnRow->setAlignment(Qt::AlignCenter);
    heroBtnRow->setSpacing(10);
    auto* heroScanAll = new QPushButton("Scan Entire Machine");
    heroScanAll->setObjectName("primaryBtn");
    heroScanAll->setMinimumHeight(36);
    auto* heroScanUser = new QPushButton("Scan Downloads & Documents");
    heroScanUser->setMinimumHeight(36);
    heroBtnRow->addWidget(heroScanAll);
    heroBtnRow->addWidget(heroScanUser);
    auto* heroHints = new QLabel("Ctrl+K Search   •   Space Quick Peek   •   Enter Open Reader   •   Ctrl+Shift+T Theme");
    heroHints->setObjectName("heroHints");
    heroHints->setAlignment(Qt::AlignCenter);
    heroLay->addWidget(heroLogo);
    heroLay->addWidget(heroTitle);
    heroLay->addWidget(heroSub);
    heroLay->addLayout(heroBtnRow);
    heroLay->addSpacing(6);
    heroLay->addWidget(heroHints);

    // Virtualized Grid View
    m_gridView = new QListView();
    m_gridView->setModel(m_model);
    m_gridView->setItemDelegate(m_cardDelegate);
    m_gridView->setViewMode(QListView::IconMode);
    m_gridView->setResizeMode(QListView::Adjust);
    m_gridView->setUniformItemSizes(true); // Crucial for 60 FPS across 50,000 items
    m_gridView->setMovement(QListView::Static);
    m_gridView->setLayoutMode(QListView::Batched);
    m_gridView->setBatchSize(48);
    m_gridView->setSpacing(6);
    m_gridView->setGridSize(m_cardDelegate->cardSize());
    m_gridView->setSelectionMode(QAbstractItemView::SingleSelection);
    m_gridView->setMouseTracking(true);
    m_gridView->setContextMenuPolicy(Qt::CustomContextMenu);

    // Quiet Minimalist Table View
    m_tableView = new QTableView();
    m_tableView->setModel(m_model);
    m_tableView->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_tableView->setSelectionMode(QAbstractItemView::SingleSelection);
    m_tableView->setAlternatingRowColors(false);
    m_tableView->verticalHeader()->setVisible(false);
    m_tableView->verticalHeader()->setDefaultSectionSize(28);
    m_tableView->setShowGrid(false);
    m_tableView->horizontalHeader()->setStretchLastSection(true);
    m_tableView->horizontalHeader()->setSectionResizeMode(LibraryModel::ColName, QHeaderView::Stretch);
    m_tableView->setColumnWidth(LibraryModel::ColFolder, 240);
    m_tableView->setColumnWidth(LibraryModel::ColPages, 68);
    m_tableView->setColumnWidth(LibraryModel::ColSize, 86);
    m_tableView->setColumnWidth(LibraryModel::ColModified, 130);
    m_tableView->setContextMenuPolicy(Qt::CustomContextMenu);

    m_libraryStack->addWidget(m_emptyHero);
    m_libraryStack->addWidget(m_gridView);
    m_libraryStack->addWidget(m_tableView);
    libLay->addWidget(m_libraryStack);

    m_tabs->addTab(libPage, "Library");
    // Hide close button on pinned Library tab
    if (auto* tb = m_tabs->tabBar()) {
        tb->setTabButton(0, QTabBar::RightSide, nullptr);
        tb->setTabButton(0, QTabBar::LeftSide, nullptr);
    }

    mainSplit->addWidget(m_tabs);

    // Right Inspector Panel (hidden by default for minimal distraction-free workspace; Ctrl+I toggles)
    m_inspector = new QWidget();
    m_inspector->setObjectName("inspectorPanel");
    m_inspector->setMinimumWidth(260);
    m_inspector->setMaximumWidth(350);
    m_inspector->setVisible(false);
    auto* inspOuter = new QVBoxLayout(m_inspector);
    inspOuter->setContentsMargins(14, 14, 14, 14);
    inspOuter->setSpacing(10);

    m_inspCover = new QLabel("Select a PDF");
    m_inspCover->setAlignment(Qt::AlignCenter);
    m_inspCover->setMinimumHeight(210);
    m_inspCover->setObjectName("inspCover");

    m_inspTitle = new QLabel("No document selected");
    QFont itf = m_inspTitle->font();
    itf.setPointSize(12);
    itf.setBold(true);
    m_inspTitle->setFont(itf);
    m_inspTitle->setWordWrap(true);

    m_inspSubtitle = new QLabel("");
    m_inspSubtitle->setWordWrap(true);
    m_inspSubtitle->setVisible(false);

    m_inspMeta = new QLabel("");
    m_inspMeta->setObjectName("inspMetaBox");
    m_inspMeta->setWordWrap(true);
    m_inspMeta->setTextInteractionFlags(Qt::TextSelectableByMouse);

    m_inspSnippet = new QLabel("");
    m_inspSnippet->setWordWrap(true);
    m_inspSnippet->setVisible(false);

    auto* actRow = new QHBoxLayout();
    actRow->setSpacing(6);
    m_inspOpenBtn = new QPushButton("Read PDF");
    m_inspOpenBtn->setObjectName("primaryBtn");
    m_inspStarBtn = new QPushButton("Star");
    m_inspRevealBtn = new QPushButton("Folder");
    actRow->addWidget(m_inspOpenBtn, 1);
    actRow->addWidget(m_inspStarBtn);
    actRow->addWidget(m_inspRevealBtn);

    auto* tagHdr = new QLabel("TAGS (COMMA SEPARATED)");
    tagHdr->setObjectName("sectionTitle");
    m_inspTags = new QLineEdit();
    m_inspTags->setPlaceholderText("e.g. research, textbook, tax-2026");

    auto* noteHdr = new QLabel("NOTES");
    noteHdr->setObjectName("sectionTitle");
    m_inspNotes = new QPlainTextEdit();
    m_inspNotes->setPlaceholderText("Quick notes about this PDF...");

    inspOuter->addWidget(m_inspCover);
    inspOuter->addWidget(m_inspTitle);
    inspOuter->addWidget(m_inspSubtitle);
    inspOuter->addLayout(actRow);
    inspOuter->addWidget(m_inspMeta);
    inspOuter->addWidget(m_inspSnippet);
    inspOuter->addWidget(tagHdr);
    inspOuter->addWidget(m_inspTags);
    inspOuter->addWidget(noteHdr);
    inspOuter->addWidget(m_inspNotes, 1);

    mainSplit->addWidget(m_inspector);
    mainSplit->setStretchFactor(0, 0);
    mainSplit->setStretchFactor(1, 1);
    mainSplit->setStretchFactor(2, 0);
    mainSplit->setSizes({195, 960, 280});

    root->addWidget(mainSplit, 1);

    // Status bar (1-line telemetry + unobtrusive scan indicator)
    m_statusLeft = new QLabel("Ready");
    m_statusProgress = new QProgressBar();
    m_statusProgress->setRange(0, 0);
    m_statusProgress->setFixedSize(96, 6);
    m_statusProgress->setVisible(false);
    m_statusRight = new QLabel("");
    statusBar()->addWidget(m_statusLeft, 1);
    statusBar()->addPermanentWidget(m_statusProgress);
    statusBar()->addPermanentWidget(m_statusRight);

    // ------------------------------------------------------------------------
    // Connections
    // ------------------------------------------------------------------------
    connect(m_searchInput, &QLineEdit::textChanged, this, [this](const QString& q) {
        m_filter.rawQuery = q.toStdString();
        m_searchDebounce.start();
    });

    connect(m_gridBtn, &QPushButton::clicked, this, [this]() {
        m_gridBtn->setChecked(true);
        m_tableBtn->setChecked(false);
        m_libraryStack->setCurrentWidget(m_ctrl->entries().empty() ? m_emptyHero : static_cast<QWidget*>(m_gridView));
    });
    connect(m_tableBtn, &QPushButton::clicked, this, [this]() {
        m_tableBtn->setChecked(true);
        m_gridBtn->setChecked(false);
        m_libraryStack->setCurrentWidget(m_ctrl->entries().empty() ? m_emptyHero : static_cast<QWidget*>(m_tableView));
    });
    connect(m_cardZoom, &QSlider::valueChanged, this, [this](int val) {
        m_cardDelegate->setCardWidth(val);
        m_gridView->setGridSize(m_cardDelegate->cardSize());
        m_model->setThumbnailTargetSize(QSize(val, static_cast<int>(val * 1.35)));
    });
    connect(m_sortCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        m_filter.sortBy = static_cast<SortField>(m_sortCombo->itemData(idx).toInt());
        runSearch();
    });

    connect(m_scanBtn, &QPushButton::clicked, this, [this]() {
        if (m_ctrl->isScanning()) {
            m_ctrl->stopScan();
        } else {
            m_ctrl->startScan({}, true);
        }
    });
    connect(heroScanAll, &QPushButton::clicked, this, [this]() { m_ctrl->startScan({}, true); });
    connect(heroScanUser, &QPushButton::clicked, this, [this]() {
        QStringList roots = {
            QStandardPaths::writableLocation(QStandardPaths::DownloadLocation),
            QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation),
            QStandardPaths::writableLocation(QStandardPaths::DesktopLocation),
        };
        m_ctrl->startScan(roots, true);
    });
    connect(m_themeBtn, &QPushButton::clicked, this, &MainWindow::toggleDarkLightTheme);

    connect(m_collectionsList, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        m_tagsList->clearSelection();
        m_foldersList->clearSelection();
        m_filter.collection = static_cast<SmartCollection>(item->data(Qt::UserRole).toInt());
        m_filter.folderPrefix.clear();
        m_filter.tagFilter.clear();
        m_tabs->setCurrentIndex(0);
        runSearch();
    });
    connect(m_tagsList, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        m_collectionsList->clearSelection();
        m_foldersList->clearSelection();
        m_filter.collection = SmartCollection::TagFilter;
        m_filter.tagFilter = item->data(Qt::UserRole).toString().toStdString();
        m_tabs->setCurrentIndex(0);
        runSearch();
    });
    connect(m_foldersList, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        m_collectionsList->clearSelection();
        m_tagsList->clearSelection();
        m_filter.collection = SmartCollection::FolderFilter;
        m_filter.folderPrefix = item->data(Qt::UserRole).toString().toStdString();
        m_tabs->setCurrentIndex(0);
        runSearch();
    });

    connect(m_gridView->selectionModel(), &QItemSelectionModel::selectionChanged, this, &MainWindow::onSelectionChanged);
    connect(m_tableView->selectionModel(), &QItemSelectionModel::selectionChanged, this, &MainWindow::onSelectionChanged);
    connect(m_gridView, &QListView::doubleClicked, this, [this](const QModelIndex& idx) {
        openDocumentTab(m_model->docIdAtRow(idx.row()));
    });
    connect(m_tableView, &QTableView::doubleClicked, this, [this](const QModelIndex& idx) {
        openDocumentTab(m_model->docIdAtRow(idx.row()));
    });
    connect(m_cardDelegate, &PdfCardDelegate::starClicked, m_ctrl, &LibraryController::toggleStar);
    connect(m_gridView, &QWidget::customContextMenuRequested, this, [this](const QPoint& p) {
        showLibraryContextMenu(m_gridView->viewport()->mapToGlobal(p));
    });
    connect(m_tableView, &QWidget::customContextMenuRequested, this, [this](const QPoint& p) {
        showLibraryContextMenu(m_tableView->viewport()->mapToGlobal(p));
    });

    // Inspector actions
    connect(m_inspOpenBtn, &QPushButton::clicked, this, [this]() {
        if (m_inspectedDocId > 0) openDocumentTab(m_inspectedDocId);
    });
    connect(m_inspStarBtn, &QPushButton::clicked, this, [this]() {
        if (m_inspectedDocId > 0) m_ctrl->toggleStar(m_inspectedDocId);
    });
    connect(m_inspRevealBtn, &QPushButton::clicked, this, [this]() {
        if (auto d = m_ctrl->getDetails(m_inspectedDocId)) {
            revealInExplorer(QString::fromStdString(d->path));
        }
    });
    connect(m_inspTags, &QLineEdit::editingFinished, this, [this]() {
        if (m_inspectedDocId > 0) {
            m_ctrl->updateTags(m_inspectedDocId, m_inspTags->text());
            refreshSidebarFacets();
        }
    });
    connect(m_inspNotes, &QPlainTextEdit::textChanged, this, [this]() {
        if (m_inspectedDocId > 0 && m_inspNotes->hasFocus()) {
            m_ctrl->updateNotes(m_inspectedDocId, m_inspNotes->toPlainText());
        }
    });

    connect(m_tabs, &QTabWidget::tabCloseRequested, this, [this](int index) {
        if (index <= 0) return;
        QWidget* w = m_tabs->widget(index);
        m_tabs->removeTab(index);
        w->deleteLater();
    });
}

void MainWindow::setupShortcuts() {
    // Only non-menu shortcuts live here (menu actions are already registered on `this` with ApplicationShortcut)
    auto bind = [&](const QKeySequence& seq, Qt::ShortcutContext ctx, auto fn) {
        auto* sc = new QShortcut(seq, this);
        sc->setContext(ctx);
        connect(sc, &QShortcut::activated, this, fn);
    };
    bind(QKeySequence("Ctrl+F"), Qt::ApplicationShortcut, [this]() {
        if (m_tabs->currentIndex() > 0) {
            if (auto* reader = qobject_cast<PdfReaderTab*>(m_tabs->currentWidget())) {
                reader->focusFindBar();
                return;
            }
        }
        if (m_minimalMode) toggleMinimalMode();
        m_searchInput->setFocus();
        m_searchInput->selectAll();
    });
    bind(QKeySequence("Space"), Qt::WindowShortcut, [this]() {
        if (m_tabs->currentIndex() == 0 && !m_searchInput->hasFocus() &&
            !m_inspTags->hasFocus() && !m_inspNotes->hasFocus()) {
            openQuickPeek();
        }
    });
    bind(QKeySequence("Return"), Qt::WindowShortcut, [this]() {
        if (m_tabs->currentIndex() == 0 && (m_gridView->hasFocus() || m_tableView->hasFocus())) {
            openSelectedInReader();
        }
    });
    bind(QKeySequence("Escape"), Qt::ApplicationShortcut, [this]() {
        if (m_minimalMode) {
            toggleMinimalMode();
            return;
        }
        if (!m_searchInput->text().isEmpty() && m_tabs->currentIndex() == 0) {
            m_searchInput->clear();
        }
    });
}

void MainWindow::runSearch() {
    SearchExecutionResult res = m_ctrl->search(m_filter);
    const size_t n = res.rows.size();
    m_model->setResults(std::move(res.rows));

    if (m_ctrl->entries().empty()) {
        m_libraryStack->setCurrentWidget(m_emptyHero);
    } else {
        m_libraryStack->setCurrentWidget(m_gridBtn->isChecked() ? static_cast<QWidget*>(m_gridView)
                                                                : static_cast<QWidget*>(m_tableView));
    }

    m_queryBadge->setText(QString("%1 PDFs • %2 ms").arg(n).arg(res.elapsedMs, 0, 'f', 2));
    updateStatusSummary(&res);
}

void MainWindow::onCatalogReloaded() {
    runSearch();
    if (!m_ctrl->isScanning()) {
        refreshSidebarFacets();
    }
    updateStatusSummary();
}

void MainWindow::onScanProgress(const IndexStats& st) {
    m_scanBtn->setText(st.scanning ? "Stop" : "Scan");
    m_statusProgress->setVisible(st.scanning || st.indexingMetadata);
    if (st.scanning) {
        QString cur = QString::fromStdString(st.currentPath);
        if (cur.size() > 48) cur = "..." + cur.right(45);
        m_statusLeft->setText(
            QString("Scanning: %1 files  |  %2 PDFs (%3s)  %4")
                .arg(st.filesScanned)
                .arg(st.pdfsDiscovered)
                .arg(st.scanElapsedSec, 0, 'f', 1)
                .arg(cur));
    } else if (st.indexingMetadata) {
        m_statusLeft->setText(QString("Indexing covers & text (%1 PDFs)...").arg(st.pdfsDiscovered));
    } else {
        updateStatusSummary();
    }
}

void MainWindow::onScanFinished(const IndexStats& st) {
    m_scanBtn->setText("Scan");
    m_statusProgress->setVisible(st.indexingMetadata);
    refreshSidebarFacets();
    updateStatusSummary();
}

void MainWindow::refreshSidebarFacets() {
    const ThemeColors& t = currentTheme();
    const QIcon tagIcon    = vectorIcon(IconId::Tag, t.textSecondary, 14);
    const QIcon folderIcon = vectorIcon(IconId::Folder, t.textSecondary, 14);

    m_tagsList->clear();
    for (const auto& tc : m_ctrl->allTags()) {
        auto* it = new QListWidgetItem(tagIcon, QString("%1 (%2)")
                                                    .arg(QString::fromStdString(tc.tag))
                                                    .arg(tc.count));
        it->setData(Qt::UserRole, QString::fromStdString(tc.tag));
        m_tagsList->addItem(it);
    }

    m_foldersList->clear();
    for (const auto& fc : m_ctrl->topFolders(16)) {
        QString full = QString::fromStdString(fc.folder);
        QString leaf = QFileInfo(full).fileName();
        if (leaf.isEmpty()) leaf = full;
        auto* it = new QListWidgetItem(folderIcon, QString("%1 (%2)").arg(leaf).arg(fc.count));
        it->setData(Qt::UserRole, full);
        it->setToolTip(full);
        m_foldersList->addItem(it);
    }
}

void MainWindow::onSelectionChanged() {
    QAbstractItemView* active = m_gridBtn->isChecked() ? static_cast<QAbstractItemView*>(m_gridView)
                                                       : static_cast<QAbstractItemView*>(m_tableView);
    QModelIndex idx = active->currentIndex();
    if (!idx.isValid()) return;
    const int row = idx.row();
    const int64_t docId = m_model->docIdAtRow(row);
    const QString snippet = m_model->snippetAtRow(row);

    // Sync selection between grid & table
    if (active == m_gridView) {
        m_tableView->selectRow(row);
    } else {
        m_gridView->setCurrentIndex(m_model->index(row, 0));
    }

    refreshInspector(docId, snippet);
}

void MainWindow::refreshInspector(int64_t docId, const QString& snippet) {
    m_inspectedDocId = docId;
    auto opt = m_ctrl->getDetails(docId);
    if (!opt.has_value()) return;
    const DocumentDetails& d = *opt;

    const ThemeColors& t = currentTheme();
    const QString title = QString::fromStdString(d.title.empty() ? d.fileName : d.title);
    m_inspTitle->setText(title);

    if (!d.author.empty()) {
        m_inspSubtitle->setText("By " + QString::fromStdString(d.author));
        m_inspSubtitle->setVisible(true);
    } else {
        m_inspSubtitle->setVisible(false);
    }

    QPixmap pm = m_ctrl->requestThumbnail(d.id, d.pathHash, QSize(240, 310));
    if (!pm.isNull()) {
        m_inspCover->setPixmap(pm.scaled(220, 260, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    } else {
        m_inspCover->setPixmap(QPixmap());
        m_inspCover->setText("Generating preview...");
    }

    const QString lblCol = t.textMuted.name();
    QString meta = "<table cellspacing='4' cellpadding='0' width='100%'>";
    auto addRow = [&](const QString& k, const QString& v) {
        meta += QString("<tr><td style='color:%1; font-size:11px; padding-right:8px;' valign='top'>%2</td>"
                        "<td style='font-size:12px;'>%3</td></tr>")
                    .arg(lblCol, k.toHtmlEscaped(), v.toHtmlEscaped());
    };
    addRow("File", QString::fromStdString(d.fileName));
    addRow("Pages", d.pageCount > 0 ? QString::number(d.pageCount) : QString("Indexing..."));
    addRow("Size", formatFileSize(d.fileSize));
    addRow("Modified", formatTimestamp(d.modifiedUtc));
    if (d.lastOpenedUtc > 0) {
        addRow("Last Read", QString("%1 (p.%2)").arg(formatTimestamp(d.lastOpenedUtc)).arg(d.lastPage + 1));
    }
    addRow("Folder", QString::fromStdString(d.folder));
    meta += "</table>";
    m_inspMeta->setText(meta);

    if (!snippet.isEmpty()) {
        m_inspSnippet->setText("Match: " + snippet);
        m_inspSnippet->setVisible(true);
    } else {
        m_inspSnippet->setVisible(false);
    }

    const bool starred = (d.flags & DocFlagStarred) != 0;
    m_inspStarBtn->setIcon(vectorIcon(starred ? IconId::StarFilled : IconId::StarOutline,
                                      starred ? t.starGold : t.textSecondary, 15));
    m_inspStarBtn->setText(starred ? "Starred" : "Star");

    if (!m_inspTags->hasFocus()) {
        m_inspTags->setText(QString::fromStdString(d.tags));
    }
    if (!m_inspNotes->hasFocus()) {
        m_inspNotes->blockSignals(true);
        m_inspNotes->setPlainText(QString::fromStdString(d.notes));
        m_inspNotes->blockSignals(false);
    }
}

void MainWindow::openSelectedInReader() {
    QAbstractItemView* active = m_gridBtn->isChecked() ? static_cast<QAbstractItemView*>(m_gridView)
                                                       : static_cast<QAbstractItemView*>(m_tableView);
    QModelIndex idx = active->currentIndex();
    if (!idx.isValid()) return;
    openDocumentTab(m_model->docIdAtRow(idx.row()));
}

void MainWindow::openDocumentTab(int64_t docId) {
    if (docId <= 0) return;

    // Reuse already-open tab if present
    for (int i = 1; i < m_tabs->count(); ++i) {
        if (auto* tab = qobject_cast<PdfReaderTab*>(m_tabs->widget(i))) {
            if (tab->docId() == docId) {
                m_tabs->setCurrentIndex(i);
                return;
            }
        }
    }

    auto opt = m_ctrl->getDetails(docId);
    if (!opt.has_value()) return;
    const DocumentDetails& d = *opt;

    const QString path = QString::fromStdString(d.path);
    if (!QFileInfo::exists(path)) {
        QMessageBox::warning(this, "File Not Found", "This PDF no longer exists at:\n" + path);
        return;
    }

    const QString title = QString::fromStdString(d.title.empty() ? d.fileName : d.title);
    auto* reader = new PdfReaderTab(docId, path, title, d.lastPage, this);
    if (m_minimalMode) reader->setMinimalMode(true);
    connect(reader, &PdfReaderTab::readingProgressChanged, m_ctrl, &LibraryController::recordReadingProgress);
    connect(reader, &PdfReaderTab::revealInExplorerRequested, this, &MainWindow::revealInExplorer);
    connect(reader, &PdfReaderTab::toggleMinimalModeRequested, this, &MainWindow::toggleMinimalMode);

    QString tabTitle = title;
    if (tabTitle.size() > 24) tabTitle = tabTitle.left(22) + "…";
    const int newIdx = m_tabs->addTab(reader, vectorIcon(IconId::FilePdf, currentTheme().accent, 15), tabTitle);
    m_tabs->setTabToolTip(newIdx, path);
    m_tabs->setCurrentIndex(newIdx);

    m_ctrl->recordReadingProgress(docId, d.lastPage, d.scrollFrac);
}

void MainWindow::openQuickPeek() {
    QAbstractItemView* active = m_gridBtn->isChecked() ? static_cast<QAbstractItemView*>(m_gridView)
                                                       : static_cast<QAbstractItemView*>(m_tableView);
    QModelIndex idx = active->currentIndex();
    if (!idx.isValid()) return;
    const int64_t docId = m_model->docIdAtRow(idx.row());
    auto opt = m_ctrl->getDetails(docId);
    if (!opt.has_value()) return;

    QuickPeekDialog dlg(*opt, m_model->snippetAtRow(idx.row()), this);
    connect(&dlg, &QuickPeekDialog::openInReaderRequested, this, &MainWindow::openDocumentTab);
    connect(&dlg, &QuickPeekDialog::revealInExplorerRequested, this, &MainWindow::revealInExplorer);
    connect(&dlg, &QuickPeekDialog::toggleStarRequested, m_ctrl, &LibraryController::toggleStar);
    dlg.exec();
}

void MainWindow::revealInExplorer(const QString& filePath) {
    const QString native = QDir::toNativeSeparators(filePath);
#ifdef _WIN32
    QProcess::startDetached("explorer.exe", {"/select,", native});
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(native).absolutePath()));
#endif
}

void MainWindow::scanCustomFolder() {
    QString dir = QFileDialog::getExistingDirectory(this, "Select Folder to Scan for PDFs");
    if (!dir.isEmpty()) {
        m_ctrl->startScan({dir}, true);
    }
}

void MainWindow::openExternalPdf() {
    QString file = QFileDialog::getOpenFileName(this, "Open PDF Document", QString(), "PDF Files (*.pdf)");
    if (file.isEmpty()) return;
    auto* reader = new PdfReaderTab(0, file, QFileInfo(file).fileName(), 0, this);
    if (m_minimalMode) reader->setMinimalMode(true);
    connect(reader, &PdfReaderTab::revealInExplorerRequested, this, &MainWindow::revealInExplorer);
    connect(reader, &PdfReaderTab::toggleMinimalModeRequested, this, &MainWindow::toggleMinimalMode);
    int idx = m_tabs->addTab(reader, QFileInfo(file).fileName());
    m_tabs->setCurrentIndex(idx);
}

void MainWindow::showLibraryContextMenu(const QPoint& globalPos) {
    QAbstractItemView* active = m_gridBtn->isChecked() ? static_cast<QAbstractItemView*>(m_gridView)
                                                       : static_cast<QAbstractItemView*>(m_tableView);
    QModelIndex idx = active->currentIndex();

    QMenu menu(this);
    if (idx.isValid()) {
        const int64_t docId = m_model->docIdAtRow(idx.row());
        const QString path = idx.data(LibraryModel::PathRole).toString();
        const bool starred = idx.data(LibraryModel::StarredRole).toBool();

        menu.addAction("Open in Reader (Enter)", this, [this, docId]() { openDocumentTab(docId); });
        menu.addAction("Quick Peek (Space)", this, &MainWindow::openQuickPeek);
        menu.addSeparator();
        menu.addAction(starred ? "Remove Star" : "Add Star", this, [this, docId]() { m_ctrl->toggleStar(docId); });
        menu.addAction("Reveal in Explorer", this, [this, path]() { revealInExplorer(path); });
        menu.addAction("Open with System Default", this, [path]() {
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        });
        menu.addAction("Copy Full Path", this, [path]() {
            QApplication::clipboard()->setText(QDir::toNativeSeparators(path));
        });
        menu.addSeparator();
        menu.addAction("Remove from Library Index", this, [this, docId]() {
            m_ctrl->removeFromLibrary(docId);
        });
        menu.addSeparator();
    }

    menu.addAction(m_minimalMode ? "Exit Minimal Interface (Ctrl+H / Esc)" : "Minimal Interface (Ctrl+H)",
                   this, &MainWindow::toggleMinimalMode);
    menu.exec(globalPos);
}

void MainWindow::toggleMinimalMode() {
    m_minimalMode = !m_minimalMode;
    if (m_minimalAct) m_minimalAct->setChecked(m_minimalMode);

    menuBar()->setVisible(!m_minimalMode);
    m_topBar->setVisible(!m_minimalMode);
    if (auto* tb = m_tabs->tabBar()) tb->setVisible(!m_minimalMode);

    if (m_minimalMode) {
        m_sidebar->setVisible(false);
        m_inspector->setVisible(false);
        statusBar()->setVisible(false);
    } else {
        m_sidebar->setVisible(!m_sidebarAct || m_sidebarAct->isChecked());
        m_inspector->setVisible(m_inspAct && m_inspAct->isChecked());
        statusBar()->setVisible(!m_statusAct || m_statusAct->isChecked());
    }

    for (int i = 1; i < m_tabs->count(); ++i) {
        if (auto* reader = qobject_cast<PdfReaderTab*>(m_tabs->widget(i))) {
            reader->setMinimalMode(m_minimalMode);
        }
    }
}

void MainWindow::toggleDarkLightTheme() {
    setDarkTheme(!currentTheme().isDark);
    updateThemeStyles();
}

void MainWindow::updateThemeStyles() {
    const ThemeColors& t = currentTheme();
    qApp->setStyleSheet(buildAppStyleSheet(t));
    applyNativeTitleBarTheme(this, t.isDark);

    m_searchIconLbl->setPixmap(vectorPixmap(IconId::Search, t.textSecondary, 14));
    m_gridBtn->setIcon(vectorIcon(IconId::Grid, t.textPrimary, 14));
    m_tableBtn->setIcon(vectorIcon(IconId::Table, t.textPrimary, 14));
    m_scanBtn->setIcon(vectorIcon(IconId::Scan, Qt::white, 14));
    m_themeBtn->setIcon(vectorIcon(t.isDark ? IconId::Sun : IconId::Moon, t.textSecondary, 15));
    m_themeBtn->setToolTip(t.isDark ? "Switch to Classic Light Theme (Ctrl+Shift+T)"
                                    : "Switch to Dark Theme (Ctrl+Shift+T)");

    m_inspOpenBtn->setIcon(vectorIcon(IconId::BookOpen, Qt::white, 14));
    m_inspRevealBtn->setIcon(vectorIcon(IconId::Folder, t.textSecondary, 14));
    m_tabs->setTabIcon(0, vectorIcon(IconId::Library, t.accent, 14));

    for (int i = 0; i < m_collectionsList->count(); ++i) {
        auto* it = m_collectionsList->item(i);
        const auto id = static_cast<IconId>(it->data(Qt::UserRole + 1).toInt());
        it->setIcon(vectorIcon(id, id == IconId::StarOutline ? t.starGold : t.textSecondary, 14));
    }
    refreshSidebarFacets();

    m_topBar->setStyleSheet(QString("#topBar { background: %1; border-bottom: 1px solid %2; }")
                                .arg(t.sidebarBg.name(), t.border.name()));
    if (auto* qb = findChild<QLabel*>("queryBadge")) {
        qb->setStyleSheet(QString("#queryBadge { color: %1; font-size: 11px; padding: 0 2px; }")
                              .arg(t.textMuted.name()));
    }
    if (auto* hs = findChild<QLabel*>("heroSub")) {
        hs->setStyleSheet(QString("color: %1; font-size: 13px;").arg(t.textSecondary.name()));
    }
    if (auto* hh = findChild<QLabel*>("heroHints")) {
        hh->setStyleSheet(QString("color: %1; font-size: 12px;").arg(t.textMuted.name()));
    }
    m_sidebar->setStyleSheet(QString("#sidebarPanel { background: %1; border-right: 1px solid %2; }")
                                 .arg(t.sidebarBg.name(), t.border.name()));
    m_inspector->setStyleSheet(QString("#inspectorPanel { background: %1; border-left: 1px solid %2; }")
                                   .arg(t.sidebarBg.name(), t.border.name()));
    m_inspSubtitle->setStyleSheet(QString("color: %1; font-size: 12px;").arg(t.textSecondary.name()));
    m_inspMeta->setStyleSheet(QString("#inspMetaBox { background: %1; border: 1px solid %2; border-radius: 0px; padding: 6px 8px; }")
                                  .arg(t.cardBg.name(), t.border.name()));
    for (auto* sec : findChildren<QLabel*>("sectionTitle")) {
        sec->setStyleSheet(QString("color: %1; font-size: 10px; font-weight: 700; letter-spacing: 0.8px; padding: 4px 2px 0 2px;")
                               .arg(t.textMuted.name()));
    }
    m_inspCover->setStyleSheet(QString("#inspCover { background: %1; border: 1px solid %2; border-radius: 0px; padding: 6px; }")
                                   .arg(t.inputBg.name(), t.border.name()));
    m_inspSnippet->setStyleSheet(QString("background: %1; border: 1px solid %2; border-radius: 0px; padding: 5px 7px; color: %3; font-size: 12px;")
                                     .arg(t.cardBg.name(), t.border.name(), t.accent.name()));

    for (int i = 1; i < m_tabs->count(); ++i) {
        if (auto* reader = qobject_cast<PdfReaderTab*>(m_tabs->widget(i))) {
            reader->refreshTheme();
        }
    }
    if (m_inspectedDocId > 0) refreshInspector(m_inspectedDocId);
    m_gridView->viewport()->update();
    m_tableView->viewport()->update();
}

void MainWindow::updateStatusSummary(const SearchExecutionResult* lastRes) {
    const IndexStats st = m_ctrl->stats();
    const double arenaMb = m_ctrl->arena().memoryBytes() / (1024.0 * 1024.0);
    const double entriesMb = (m_ctrl->entries().capacity() * sizeof(DocumentEntry)) / (1024.0 * 1024.0);

    QString left = QString("Library: %1 PDFs (%2 total)")
                       .arg(st.pdfsDiscovered)
                       .arg(formatFileSize(st.totalBytes));
    if (lastRes) {
        left += QString("  |  Showing %1 matches in %2 ms (%3%4)")
                    .arg(m_model->rowCount())
                    .arg(lastRes->elapsedMs, 0, 'f', 2)
                    .arg(lastRes->usedAvx2 ? "AVX2 SIMD" : "Scalar")
                    .arg(lastRes->usedFts5 ? " + FTS5" : "");
    }
    m_statusLeft->setText(left);
    m_statusRight->setText(QString("Catalog RAM: %1 MB").arg(arenaMb + entriesMb, 0, 'f', 2));
}

} // namespace folio::ui
