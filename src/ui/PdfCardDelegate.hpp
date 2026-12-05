#pragma once

#include <QStyledItemDelegate>

namespace folio::ui {

class PdfCardDelegate : public QStyledItemDelegate {
    Q_OBJECT
public:
    explicit PdfCardDelegate(QObject* parent = nullptr);

    void setCardWidth(int widthPx);
    int  cardWidth() const noexcept { return m_cardWidth; }
    QSize cardSize() const noexcept;

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    bool editorEvent(QEvent* event, QAbstractItemModel* model, const QStyleOptionViewItem& option, const QModelIndex& index) override;

signals:
    void starClicked(int64_t docId);
    void quickPeekClicked(int64_t docId);

private:
    QRect starButtonRect(const QRect& cardRect) const noexcept;
    int   m_cardWidth = 200;
};

} // namespace folio::ui
