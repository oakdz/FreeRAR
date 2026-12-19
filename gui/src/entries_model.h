// FreeRAR GUI — archive entries list model with folder navigation and search
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QAbstractListModel>
#include <QString>
#include <QVector>

struct EntryInfo {
    QString path;
    QString symlink;
    qint64 size = 0;
    qint64 mtime = 0;
    quint32 mode = 0;
    bool isDir = false;
    bool isSymlink = false;
    bool isEncrypted = false;
};

class EntriesModel : public QAbstractListModel {
    Q_OBJECT
public:
    enum Roles {
        NameRole = Qt::UserRole + 1,
        PathRole,
        SizeTextRole,
        SizeBytesRole,
        TypeRole,
        ModifiedRole,
        ModeRole,
        IsDirRole,
        IsSymlinkRole,
        IsEncryptedRole,
        IconKindRole, // 0 folder, 1 file, 2 symlink, 3 encrypted
        SyntheticRole,
    };

    explicit EntriesModel(QObject* parent = nullptr);

    void setEntries(const QVector<EntryInfo>& entries);
    void clear();
    void setView(const QString& dirPrefix, const QString& search);
    void sortBy(int column);
    int sortColumn() const { return sort_column_; }
    bool sortAscending() const { return sort_asc_; }

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString currentDir() const { return current_dir_; }
    const EntryInfo* entryForPath(const QString& path) const;

private:
    struct Row {
        QString name;
        QString fullPath; // folders end with '/'
        bool isDir = false;
        bool synthetic = false;
        int entryIndex = -1;
    };
    void rebuild();
    void rebuildFolder();
    void rebuildSearch();
    void applySort();

    QVector<EntryInfo> entries_;
    QVector<Row> rows_;
    QString current_dir_;
    QString search_;
    int sort_column_ = -1;
    bool sort_asc_ = true;
};
