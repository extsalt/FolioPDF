#pragma once

#include "core/DocumentTypes.hpp"
#include "core/PdfEngine.hpp"

#include <QDialog>
#include <QLabel>
#include <QPushButton>
#include <QString>

namespace folio::ui {

class QuickPeekDialog : public QDialog {
    Q_OBJECT
public:
    explicit QuickPeekDialog(const DocumentDetails& details,
                             const QString& snippet,
                             QWidget* parent = nullptr);

signals:
    void openInReaderRequested(int64_t docId);
    void revealInExplorerRequested(const QString& path);
    void toggleStarRequested(int64_t docId);

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    void renderCurrentPage();

    DocumentDetails m_details;
    int             m_pageIndex = 0;
    QLabel*         m_imageLabel = nullptr;
    QLabel*         m_pageInfoLabel = nullptr;
    QPushButton*    m_prevBtn = nullptr;
    QPushButton*    m_nextBtn = nullptr;
    QPushButton*    m_starBtn = nullptr;
};

} // namespace folio::ui
