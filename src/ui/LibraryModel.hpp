#pragma once

#include "core/LibraryController.hpp"

#include <QAbstractTableModel>
#include <QSize>

#include <vector>

namespace folio::ui {

class LibraryModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum CustomRoles {
        DocIdRole        = Qt::UserRole + 1,
        PathRole         = Qt::UserRole + 2,
        TitleRole        = Qt::UserRole + 3,
        FileNameRole     = Qt::UserRole + 4,
        FolderRole       = Qt::UserRole + 5,
        AuthorRole       = Qt::UserRole + 6,
        TagsRole         = Qt::UserRole + 7,
        PageCountRole    = Qt::UserRole + 8,
        FileSizeRole     = Qt::UserRole + 9,
        ModifiedUtcRole  = Qt::UserRole + 10,
        LastPageRole     = Qt::UserRole + 11,
        AspectRatioRole  = Qt::UserRole + 12,
        StarredRole      = Qt::UserRole + 13,
        SnippetRole      = Qt::UserRole + 14,
        ThumbPixmapRole  = Qt::UserRole + 15,
        CorruptRole      = Qt::UserRole + 16,
    };

    enum Columns {
        ColName = 0,
        ColFolder,
        ColPages,
        ColSize,
        ColModified,
        ColProgress,
        ColCount
    };

    explicit LibraryModel(LibraryController* ctrl, QObject* parent = nullptr);

    void setResults(std::vector<SearchResultRow> rows);
    void setThumbnailTargetSize(QSize size) { m_thumbSize = size; }

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

    int64_t docIdAtRow(int row) const noexcept;
    const DocumentEntry* entryAtRow(int row) const noexcept;
    QString snippetAtRow(int row) const;

public slots:
    void onDocumentUpdated(int64_t docId);

private:
    LibraryController* m_ctrl = nullptr;
    std::vector<SearchResultRow> m_rows;
    std::unordered_map<int64_t, int> m_docIdToRow;
    QSize m_thumbSize{220, 290};
};

} // namespace folio::ui
