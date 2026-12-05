#include "ui/PdfCardDelegate.hpp"
#include "ui/Icons.hpp"
#include "ui/LibraryModel.hpp"
#include "ui/Theme.hpp"

#include <QMouseEvent>
#include <QPainter>

namespace folio::ui {

PdfCardDelegate::PdfCardDelegate(QObject* parent) : QStyledItemDelegate(parent) {}

void PdfCardDelegate::setCardWidth(int widthPx) {
    m_cardWidth = qBound(140, widthPx, 320);
}

QSize PdfCardDelegate::cardSize() const noexcept {
    const int coverH = static_cast<int>(m_cardWidth * 1.18);
    return QSize(m_cardWidth, coverH + 60);
}

QRect PdfCardDelegate::starButtonRect(const QRect& cardRect) const noexcept {
    return QRect(cardRect.right() - 28, cardRect.top() + 6, 22, 22);
}

QSize PdfCardDelegate::sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const {
    return cardSize();
}

void PdfCardDelegate::paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const {
    if (!index.isValid()) return;

    p->save();
    p->setRenderHint(QPainter::SmoothPixmapTransform, true);

    const ThemeColors& t = currentTheme();
    const QRect outer = option.rect.adjusted(4, 4, -4, -4);
    const bool selected = (option.state & QStyle::State_Selected) != 0;
    const bool hovered  = (option.state & QStyle::State_MouseOver) != 0;

    // Sharp flat utilitarian tile (0px corners, 1px structural border)
    p->fillRect(outer, selected ? t.cardSelectedBg : (hovered ? t.cardHoverBg : t.cardBg));
    p->setPen(QPen(selected ? t.accent : (hovered ? t.borderStrong : t.border), selected ? 1.5 : 1.0));
    p->drawRect(outer);

    // Cover area
    const QRect coverZone = outer.adjusted(9, 9, -9, -56);
    const double aspect = qBound(0.45, index.data(LibraryModel::AspectRatioRole).toDouble(), 1.6);
    const int pageCount = index.data(LibraryModel::PageCountRole).toInt();

    int paperW = coverZone.width();
    int paperH = static_cast<int>(paperW / aspect);
    if (paperH > coverZone.height()) {
        paperH = coverZone.height();
        paperW = static_cast<int>(paperH * aspect);
    }
    const QRect paperRect(
        coverZone.center().x() - paperW / 2,
        coverZone.center().y() - paperH / 2,
        paperW,
        paperH);

    // Subtle back-page sheet only on hover/selection for a calm, minimal grid
    if (pageCount > 1 && (hovered || selected)) {
        const QRect backSheet = paperRect.translated(3, 3);
        p->fillRect(backSheet, t.isDark ? QColor("#2D3038") : QColor("#DDE0E6"));
        p->setPen(QPen(t.borderStrong, 1));
        p->drawRect(backSheet);
    }

    // Crisp drop shadow
    p->fillRect(paperRect.adjusted(2, 2, 2, 2), QColor(0, 0, 0, t.isDark ? 95 : 30));

    // Cover bitmap or sharp skeleton
    const QPixmap thumb = index.data(LibraryModel::ThumbPixmapRole).value<QPixmap>();
    if (!thumb.isNull()) {
        p->fillRect(paperRect, Qt::white);
        p->drawPixmap(paperRect, thumb);
    } else {
        p->fillRect(paperRect, t.isDark ? QColor("#1D1F25") : QColor("#F3F4F6"));
        const int pad = qMax(8, paperRect.width() / 8);
        for (int line = 0; line < 5; ++line) {
            int y = paperRect.top() + pad + line * 11;
            if (y + 4 > paperRect.bottom() - pad) break;
            int w = (line == 0) ? (paperRect.width() - pad * 2) : ((paperRect.width() - pad * 2) * (9 - line)) / 10;
            p->fillRect(QRect(paperRect.left() + pad, y, w, line == 0 ? 5 : 3),
                        t.isDark ? QColor("#353944") : QColor("#CBD0D8"));
        }
        QFont f = p->font();
        f.setPointSize(8);
        f.setBold(true);
        p->setFont(f);
        p->setPen(t.accent);
        p->drawText(paperRect.adjusted(0, 0, -6, -6), Qt::AlignRight | Qt::AlignBottom, "PDF");
    }

    // Flat reading progress strip at bottom of cover
    const int lastPage = index.data(LibraryModel::LastPageRole).toInt();
    if (pageCount > 0 && lastPage > 0) {
        const double frac = qBound(0.05, static_cast<double>(lastPage + 1) / pageCount, 1.0);
        const QRect track(paperRect.left(), paperRect.bottom() - 3, paperRect.width(), 3);
        p->fillRect(track, t.progressTrack);
        p->fillRect(QRect(track.left(), track.top(), static_cast<int>(track.width() * frac), 3), t.accent);
    }

    p->setPen(QPen(t.borderStrong, 1));
    p->drawRect(paperRect);

    // Minimal corner page badge (shows size too on hover/select)
    const uint64_t sizeBytes = index.data(LibraryModel::FileSizeRole).toULongLong();
    QString pillText;
    if (hovered || selected) {
        pillText = (pageCount > 0 ? QString::number(pageCount) + "p | " : QString()) + formatFileSize(sizeBytes);
    } else if (pageCount > 0) {
        pillText = QString::number(pageCount) + "p";
    }
    if (!pillText.isEmpty()) {
        QFont pf = p->font();
        pf.setPointSize(8);
        pf.setBold(true);
        p->setFont(pf);
        const QFontMetrics pfm(pf);
        const int pw = pfm.horizontalAdvance(pillText) + 8;
        const QRect badgeRect(outer.left() + 10, coverZone.bottom() - 18, qMin(pw, outer.width() - 20), 16);
        p->fillRect(badgeRect, t.badgeBg);
        p->setPen(t.badgeText);
        p->drawText(badgeRect, Qt::AlignCenter, pillText);
    }

    // Top-right flat vector Star toggle
    const bool starred = index.data(LibraryModel::StarredRole).toBool();
    if (starred || hovered || selected) {
        const QRect sr = starButtonRect(outer);
        p->fillRect(sr, t.badgeBg);
        p->setPen(QPen(starred ? t.accent : t.borderStrong, 1));
        p->drawRect(sr);
        QPixmap starPm = vectorPixmap(starred ? IconId::StarFilled : IconId::StarOutline,
                                      starred ? t.starGold : t.textSecondary, 13);
        const QRect iconR(sr.center().x() - 6, sr.center().y() - 6, 13, 13);
        p->drawPixmap(iconR, starPm);
    }

    // Title & subtitle
    const QString title   = index.data(LibraryModel::TitleRole).toString();
    const QString author  = index.data(LibraryModel::AuthorRole).toString();
    const QString folder  = index.data(LibraryModel::FolderRole).toString();
    const QString snippet = index.data(LibraryModel::SnippetRole).toString();

    const QRect textArea(outer.left() + 9, coverZone.bottom() + 6, outer.width() - 18, 44);
    QFont tf = option.font;
    tf.setPointSize(9);
    tf.setBold(true);
    p->setFont(tf);
    p->setPen(t.textPrimary);

    const QFontMetrics tfm(tf);
    const QString elidedTitle = tfm.elidedText(title, Qt::ElideMiddle, textArea.width());
    p->drawText(QRect(textArea.left(), textArea.top(), textArea.width(), 19),
                Qt::AlignLeft | Qt::AlignVCenter, elidedTitle);

    QFont subF = option.font;
    subF.setPointSize(8);
    p->setFont(subF);
    p->setPen(!snippet.isEmpty() ? t.accent : t.textSecondary);
    QString subText = !snippet.isEmpty() ? snippet : (!author.isEmpty() ? author : folder);
    subText.replace('\n', ' ');
    const QFontMetrics sfm(subF);
    p->drawText(QRect(textArea.left(), textArea.top() + 20, textArea.width(), 18),
                Qt::AlignLeft | Qt::AlignVCenter, sfm.elidedText(subText, Qt::ElideMiddle, textArea.width()));

    p->restore();
}

bool PdfCardDelegate::editorEvent(QEvent* event, QAbstractItemModel*, const QStyleOptionViewItem& option, const QModelIndex& index) {
    if (event->type() == QEvent::MouseButtonRelease) {
        auto* me = static_cast<QMouseEvent*>(event);
        if (me->button() == Qt::LeftButton) {
            const QRect outer = option.rect.adjusted(4, 4, -4, -4);
            if (starButtonRect(outer).contains(me->pos())) {
                const int64_t docId = index.data(LibraryModel::DocIdRole).toLongLong();
                emit starClicked(docId);
                return true;
            }
        }
    }
    return false;
}

} // namespace folio::ui
