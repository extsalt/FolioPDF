#include "ui/QuickPeekDialog.hpp"
#include "ui/Theme.hpp"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QPixmap>
#include <QScrollArea>
#include <QVBoxLayout>

namespace folio::ui {

QuickPeekDialog::QuickPeekDialog(const DocumentDetails& details,
                                 const QString& snippet,
                                 QWidget* parent)
    : QDialog(parent), m_details(details) {
    setWindowTitle(QString::fromStdString(details.title.empty() ? details.fileName : details.title) + " — Quick Peek");
    resize(880, 720);
    applyNativeTitleBarTheme(this, currentTheme().isDark);

    const ThemeColors& t = currentTheme();
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 14, 16, 14);
    root->setSpacing(10);

    // Header bar
    auto* hdr = new QHBoxLayout();
    auto* titleLbl = new QLabel(QString::fromStdString(details.title.empty() ? details.fileName : details.title));
    QFont tf = titleLbl->font();
    tf.setPointSize(13);
    tf.setBold(true);
    titleLbl->setFont(tf);
    titleLbl->setWordWrap(true);

    m_starBtn = new QPushButton((details.flags & DocFlagStarred) ? "★ Starred" : "☆ Star");
    auto* openBtn = new QPushButton("Open Reader (Enter)");
    openBtn->setObjectName("primaryBtn");
    auto* revealBtn = new QPushButton("Reveal Folder");

    hdr->addWidget(titleLbl, 1);
    hdr->addWidget(m_starBtn);
    hdr->addWidget(revealBtn);
    hdr->addWidget(openBtn);
    root->addLayout(hdr);

    // Metadata strip
    QString meta = QString("%1  •  %2  •  %3 pages")
                       .arg(QString::fromStdString(details.path))
                       .arg(formatFileSize(details.fileSize))
                       .arg(details.pageCount > 0 ? details.pageCount : 0);
    if (!details.author.empty()) {
        meta += "  •  By " + QString::fromStdString(details.author);
    }
    auto* metaLbl = new QLabel(meta);
    metaLbl->setStyleSheet(QString("color: %1; font-size: 12px;").arg(t.textSecondary.name()));
    metaLbl->setWordWrap(true);
    root->addWidget(metaLbl);

    if (!snippet.isEmpty()) {
        auto* snipLbl = new QLabel("Match: " + snippet);
        snipLbl->setWordWrap(true);
        snipLbl->setStyleSheet(QString("background: %1; border: 1px solid %2; border-radius: 0px; padding: 5px 8px; color: %3;")
                                   .arg(t.cardBg.name(), t.border.name(), t.accent.name()));
        root->addWidget(snipLbl);
    }

    // Page preview viewport
    auto* scroll = new QScrollArea();
    scroll->setWidgetResizable(true);
    scroll->setAlignment(Qt::AlignCenter);
    scroll->setStyleSheet(QString("background: %1; border: 1px solid %2; border-radius: 0px;")
                              .arg(t.inputBg.name(), t.border.name()));

    m_imageLabel = new QLabel();
    m_imageLabel->setAlignment(Qt::AlignCenter);
    scroll->setWidget(m_imageLabel);
    root->addWidget(scroll, 1);

    // Page flip bar
    auto* nav = new QHBoxLayout();
    m_prevBtn = new QPushButton("← Previous Page");
    m_nextBtn = new QPushButton("Next Page →");
    m_pageInfoLabel = new QLabel();
    m_pageInfoLabel->setAlignment(Qt::AlignCenter);
    auto* closeBtn = new QPushButton("Close (Esc / Space)");

    nav->addWidget(m_prevBtn);
    nav->addWidget(m_pageInfoLabel, 1);
    nav->addWidget(m_nextBtn);
    nav->addWidget(closeBtn);
    root->addLayout(nav);

    m_pageIndex = qBound(0, details.lastPage, qMax(0, details.pageCount - 1));

    connect(m_prevBtn, &QPushButton::clicked, this, [this]() {
        if (m_pageIndex > 0) {
            --m_pageIndex;
            renderCurrentPage();
        }
    });
    connect(m_nextBtn, &QPushButton::clicked, this, [this]() {
        if (m_pageIndex + 1 < m_details.pageCount) {
            ++m_pageIndex;
            renderCurrentPage();
        }
    });
    connect(openBtn, &QPushButton::clicked, this, [this]() {
        emit openInReaderRequested(m_details.id);
        accept();
    });
    connect(revealBtn, &QPushButton::clicked, this, [this]() {
        emit revealInExplorerRequested(QString::fromStdString(m_details.path));
    });
    connect(m_starBtn, &QPushButton::clicked, this, [this]() {
        emit toggleStarRequested(m_details.id);
        const bool nowStar = (m_details.flags & DocFlagStarred) == 0;
        if (nowStar) m_details.flags |= DocFlagStarred;
        else m_details.flags &= static_cast<uint8_t>(~DocFlagStarred);
        m_starBtn->setText(nowStar ? "★ Starred" : "☆ Star");
    });
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::reject);

    renderCurrentPage();
}

void QuickPeekDialog::renderCurrentPage() {
    QImage img = PdfEngine::renderPageThumbnail(m_details.path, m_pageIndex, 760);
    if (!img.isNull()) {
        m_imageLabel->setPixmap(QPixmap::fromImage(img));
    } else {
        m_imageLabel->setText("Unable to render page preview.");
    }
    const int total = qMax(1, m_details.pageCount);
    m_pageInfoLabel->setText(QString("Page %1 of %2").arg(m_pageIndex + 1).arg(total));
    m_prevBtn->setEnabled(m_pageIndex > 0);
    m_nextBtn->setEnabled(m_pageIndex + 1 < m_details.pageCount);
}

void QuickPeekDialog::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Space || event->key() == Qt::Key_Escape) {
        reject();
        return;
    }
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        emit openInReaderRequested(m_details.id);
        accept();
        return;
    }
    if (event->key() == Qt::Key_Left || event->key() == Qt::Key_PageUp) {
        m_prevBtn->click();
        return;
    }
    if (event->key() == Qt::Key_Right || event->key() == Qt::Key_PageDown) {
        m_nextBtn->click();
        return;
    }
    QDialog::keyPressEvent(event);
}

} // namespace folio::ui
