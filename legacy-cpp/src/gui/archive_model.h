// FreeRAR GUI — archive entry table model with folder navigation and search
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QAbstractTableModel>
#include <QIcon>
#include <QSortFilterProxyModel>
#include <QString>
#include <QVector>

#include <vector>

#include "../core/freerar.h"

class ArchiveModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { NameCol = 0, SizeCol, TypeCol, ModifiedCol, ModeCol, ColumnCount };

    explicit ArchiveModel(QObject* parent = nullptr);

    void setEntries(std::vector<freerar::Entry> entries);
    void clear();

    // Navigate into a virtual folder (prefix like "docs/sub/") and/or filter by
    // a case-insensitive search string (search spans the whole archive).
    void setView(const QString& dirPrefix, const QString& search);
    QString currentDir() const { return current_dir_; }
    QString searchText() const { return search_; }

    int entryRowCount() const { return static_cast<int>(entries_.size()); }
    const freerar::Entry* allEntries() const { return entries_.data(); }

    // Visible-row accessors
    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

    const freerar::Entry* entryAtRow(int row) const; // nullptr for synthetic folders
    QString fullPathAtRow(int row) const;            // dirs end with '/'
    bool isDirAtRow(int row) const;
    bool isSyntheticAtRow(int row) const;
    QString nameAtRow(int row) const;

private:
    struct Row {
        QString name;
        QString full_path;
        bool is_dir = false;
        bool synthetic = false;
        int entry_index = -1;
    };

    void rebuild();
    void rebuildSearch();
    void rebuildFolder();

    std::vector<freerar::Entry> entries_;
    QVector<Row> rows_;
    QString current_dir_; // "" for root, otherwise ends with '/'
    QString search_;
    QIcon dir_icon_;
    QIcon file_icon_;
    QIcon link_icon_;
};

// Sorting proxy: folders first when sorting by name, numeric size/time sorting.
class ArchiveProxyModel : public QSortFilterProxyModel {
    Q_OBJECT
public:
    explicit ArchiveProxyModel(QObject* parent = nullptr);
    bool lessThan(const QModelIndex& left, const QModelIndex& right) const override;
};
