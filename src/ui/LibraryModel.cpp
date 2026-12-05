#include "ui/LibraryModel.hpp"
#include "ui/Theme.hpp"

#include <QFileInfo>
#include <QPixmap>

namespace folio::ui {

LibraryModel::LibraryModel(LibraryController* ctrl, QObject* parent)
    : QAbstractTableModel(parent), m_ctrl(ctrl) {
    connect(m_ctrl, &LibraryController::documentUpdated, this, &LibraryModel::onDocumentUpdated);
}

void LibraryModel::setResults(std::vector<SearchResultRow> rows) {
    beginResetModel();
    m_rows = std::move(rows);
    m_docIdToRow.clear();
    m_docIdToRow.reserve(m_rows.size());
    for (int i = 0; i < static_cast<int>(m_rows.size()); ++i) {
        if (const DocumentEntry* e = m_ctrl->entryAt(m_rows[static_cast<size_t>(i)].catalogIndex)) {
            m_docIdToRow[e->id] = i;
        }
    }
    endResetModel();
}

int LibraryModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) return 0;
    return static_cast<int>(m_rows.size());
}

int LibraryModel::columnCount(const QModelIndex& parent) const {
    if (parent.isValid()) return 0;
    return ColCount;
}

QVariant LibraryModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(m_rows.size()))
        return {};

    const SearchResultRow& r = m_rows[static_cast<size_t>(index.row())];
    const DocumentEntry* e = m_ctrl->entryAt(r.catalogIndex);
    if (!e) return {};

    const StringArena& arena = m_ctrl->arena();
    auto svToQStr = [](std::string_view sv) {
        return QString::fromUtf8(sv.data(), static_cast<int>(sv.size()));
    };

    const QString fileName = svToQStr(arena.view(e->fileName));
    const QString title    = svToQStr(arena.view(e->title));
    const QString display  = title.isEmpty() ? fileName : title;

    switch (role) {
        case DocIdRole:
            return QVariant::fromValue<qint64>(e->id);
        case PathRole:
            return svToQStr(arena.view(e->path));
        case TitleRole:
            return display;
        case FileNameRole:
            return fileName;
        case FolderRole:
            return svToQStr(arena.view(e->folder));
        case AuthorRole:
            return svToQStr(arena.view(e->author));
        case TagsRole:
            return svToQStr(arena.view(e->tags));
        case PageCountRole:
            return e->pageCount;
        case FileSizeRole:
            return QVariant::fromValue<qulonglong>(e->fileSize);
        case ModifiedUtcRole:
            return QVariant::fromValue<qint64>(e->modifiedUtc);
        case LastPageRole:
            return e->lastPage;
        case AspectRatioRole:
            return e->aspectRatio;
        case StarredRole:
            return (e->flags & DocFlagStarred) != 0;
        case CorruptRole:
            return (e->flags & DocFlagCorrupt) != 0;
        case SnippetRole:
            return QString::fromUtf8(r.snippet.data(), static_cast<int>(r.snippet.size()));
        case ThumbPixmapRole:
            return m_ctrl->requestThumbnail(e->id, e->pathHash, m_thumbSize);
        case Qt::DecorationRole:
            if (index.column() == ColName) {
                QPixmap pm = m_ctrl->requestThumbnail(e->id, e->pathHash, QSize(32, 42));
                if (!pm.isNull()) return pm.scaled(26, 34, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            }
            return {};
        case Qt::DisplayRole:
            switch (index.column()) {
                case ColName:
                    return display;
                case ColFolder:
                    return svToQStr(arena.view(e->folder));
                case ColPages:
                    return e->pageCount > 0 ? QString::number(e->pageCount) : QString("-");
                case ColSize:
                    return formatFileSize(e->fileSize);
                case ColModified:
                    return formatTimestamp(e->modifiedUtc);
                case ColProgress:
                    if (e->pageCount > 0 && e->lastPage > 0) {
                        int pct = qBound(1, ((e->lastPage + 1) * 100) / e->pageCount, 100);
                        return QString("%1% (p.%2)").arg(pct).arg(e->lastPage + 1);
                    }
                    return (e->lastOpenedUtc > 0) ? QString("Opened") : QString("Unread");
            }
            return {};
        case Qt::ToolTipRole:
            return QString("%1\n%2\n%3 • %4 pages")
                .arg(display, svToQStr(arena.view(e->path)), formatFileSize(e->fileSize))
                .arg(e->pageCount > 0 ? e->pageCount : 0);
        case Qt::TextAlignmentRole:
            if (index.column() == ColPages || index.column() == ColSize)
                return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
            return static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
    }
    return {};
}

QVariant LibraryModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
    switch (section) {
        case ColName:     return "Title / Filename";
        case ColFolder:   return "Folder";
        case ColPages:    return "Pages";
        case ColSize:     return "Size";
        case ColModified: return "Modified";
        case ColProgress: return "Reading";
    }
    return {};
}

int64_t LibraryModel::docIdAtRow(int row) const noexcept {
    if (const DocumentEntry* e = entryAtRow(row)) return e->id;
    return 0;
}

const DocumentEntry* LibraryModel::entryAtRow(int row) const noexcept {
    if (row < 0 || row >= static_cast<int>(m_rows.size())) return nullptr;
    return m_ctrl->entryAt(m_rows[static_cast<size_t>(row)].catalogIndex);
}

QString LibraryModel::snippetAtRow(int row) const {
    if (row < 0 || row >= static_cast<int>(m_rows.size())) return {};
    const auto& s = m_rows[static_cast<size_t>(row)].snippet;
    return QString::fromUtf8(s.data(), static_cast<int>(s.size()));
}

void LibraryModel::onDocumentUpdated(int64_t docId) {
    auto it = m_docIdToRow.find(docId);
    if (it == m_docIdToRow.end()) return;
    const int row = it->second;
    emit dataChanged(index(row, 0), index(row, ColCount - 1));
}

} // namespace folio::ui
