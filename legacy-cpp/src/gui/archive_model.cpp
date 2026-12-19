// FreeRAR GUI — archive entry table model (implementation)
// SPDX-License-Identifier: GPL-3.0-or-later

#include "archive_model.h"

#include <QApplication>
#include <QFileInfo>
#include <QHash>
#include <QStyle>

ArchiveModel::ArchiveModel(QObject* parent) : QAbstractTableModel(parent) {
    QStyle* st = QApplication::style();
    dir_icon_ = st->standardIcon(QStyle::SP_DirIcon);
    file_icon_ = st->standardIcon(QStyle::SP_FileIcon);
    link_icon_ = st->standardIcon(QStyle::SP_FileLinkIcon);
}

void ArchiveModel::setEntries(std::vector<freerar::Entry> entries) {
    beginResetModel();
    entries_ = std::move(entries);
    current_dir_.clear();
    search_.clear();
    rebuild();
    endResetModel();
}

void ArchiveModel::clear() {
    beginResetModel();
    entries_.clear();
    rows_.clear();
    current_dir_.clear();
    search_.clear();
    endResetModel();
}

void ArchiveModel::setView(const QString& dirPrefix, const QString& search) {
    QString prefix = dirPrefix;
    prefix.replace('\\', '/');
    while (prefix.startsWith('/')) prefix.remove(0, 1);
    if (!prefix.isEmpty() && !prefix.endsWith('/')) prefix += '/';
    beginResetModel();
    current_dir_ = prefix;
    search_ = search.trimmed();
    rebuild();
    endResetModel();
}

void ArchiveModel::rebuild() {
    rows_.clear();
    if (search_.isEmpty()) rebuildFolder();
    else rebuildSearch();
}

void ArchiveModel::rebuildSearch() {
    for (size_t i = 0; i < entries_.size(); ++i) {
        const auto& e = entries_[static_cast<size_t>(i)];
        QString path = QString::fromUtf8(e.path.c_str());
        QString shown = path;
        while (shown.endsWith('/')) shown.chop(1);
        if (shown.isEmpty()) continue;
        if (!shown.contains(search_, Qt::CaseInsensitive)) continue;
        Row r;
        r.name = shown;
        r.full_path = path;
        r.is_dir = e.is_dir;
        r.synthetic = false;
        r.entry_index = static_cast<int>(i);
        rows_.push_back(r);
    }
}

void ArchiveModel::rebuildFolder() {
    const QString& prefix = current_dir_;
    QHash<QString, int> dir_rows; // child folder name -> row index
    auto add_dir = [&](const QString& name) -> int {
        auto it = dir_rows.find(name);
        if (it != dir_rows.end()) return it.value();
        Row r;
        r.name = name;
        r.full_path = prefix + name + QLatin1Char('/');
        r.is_dir = true;
        r.synthetic = true;
        r.entry_index = -1;
        rows_.push_back(r);
        int idx = rows_.size() - 1;
        dir_rows.insert(name, idx);
        return idx;
    };
    for (size_t i = 0; i < entries_.size(); ++i) {
        const auto& e = entries_[static_cast<size_t>(i)];
        QString path = QString::fromUtf8(e.path.c_str());
        if (!path.startsWith(prefix)) continue;
        QString rel = path.mid(prefix.size());
        if (rel.isEmpty()) continue;
        // Strip nothing for files; directories may or may not end with '/'.
        int slash = rel.indexOf('/');
        if (slash >= 0) {
            QString child = rel.left(slash);
            if (child.isEmpty()) continue;
            int idx = add_dir(child);
            // An explicit directory entry upgrades a synthetic folder row.
            if (slash == rel.size() - 1 && e.is_dir) {
                rows_[idx].synthetic = false;
                rows_[idx].entry_index = static_cast<int>(i);
            }
            continue;
        }
        if (e.is_dir) {
            int idx = add_dir(rel);
            rows_[idx].synthetic = false;
            rows_[idx].entry_index = static_cast<int>(i);
            continue;
        }
        Row r;
        r.name = rel;
        r.full_path = path;
        r.is_dir = false;
        r.synthetic = false;
        r.entry_index = static_cast<int>(i);
        rows_.push_back(r);
    }
}

const freerar::Entry* ArchiveModel::entryAtRow(int row) const {
    if (row < 0 || row >= rows_.size()) return nullptr;
    int ei = rows_[row].entry_index;
    if (ei < 0 || ei >= static_cast<int>(entries_.size())) return nullptr;
    return &entries_[static_cast<size_t>(ei)];
}

QString ArchiveModel::fullPathAtRow(int row) const {
    if (row < 0 || row >= rows_.size()) return {};
    return rows_[row].full_path;
}

bool ArchiveModel::isDirAtRow(int row) const {
    return row >= 0 && row < rows_.size() && rows_[row].is_dir;
}

bool ArchiveModel::isSyntheticAtRow(int row) const {
    return row >= 0 && row < rows_.size() && rows_[row].synthetic;
}

QString ArchiveModel::nameAtRow(int row) const {
    if (row < 0 || row >= rows_.size()) return {};
    return rows_[row].name;
}

int ArchiveModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : rows_.size();
}

int ArchiveModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant ArchiveModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= rows_.size()) return {};
    const Row& row = rows_[index.row()];
    const freerar::Entry* e = entryAtRow(index.row());

    if (role == Qt::DisplayRole) {
        switch (index.column()) {
            case NameCol:
                return row.is_dir ? row.name + QLatin1Char('/') : row.name;
            case SizeCol:
                if (row.is_dir || !e) return QString();
                return QString::fromStdString(freerar::human_size(static_cast<uint64_t>(e->size)));
            case TypeCol:
                if (row.is_dir) return QStringLiteral("Folder");
                if (!e) return QStringLiteral("File");
                if (e->is_symlink) return QStringLiteral("Symlink");
                if (e->is_encrypted) return QStringLiteral("Encrypted file");
                {
                    QString suffix = QFileInfo(row.name).suffix().toUpper();
                    return suffix.isEmpty() ? QStringLiteral("File") : suffix + QStringLiteral(" file");
                }
            case ModifiedCol:
                if (!e || e->mtime <= 0) return QStringLiteral("-");
                return QString::fromStdString(freerar::format_time(e->mtime));
            case ModeCol:
                if (!e) return row.is_dir ? QStringLiteral("drwxr-xr-x") : QString();
                return QString::fromStdString(freerar::mode_string(e->mode));
        }
    }
    if (role == Qt::DecorationRole && index.column() == NameCol) {
        if (row.is_dir) return dir_icon_;
        if (e && e->is_symlink) return link_icon_;
        return file_icon_;
    }
    if (role == Qt::TextAlignmentRole && index.column() == SizeCol) {
        return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
    }
    if (role == Qt::ToolTipRole && index.column() == NameCol) {
        QString tip = row.full_path;
        if (e && e->is_symlink && !e->symlink.empty()) {
            tip += QStringLiteral("\n\u2192 ") + QString::fromUtf8(e->symlink.c_str());
        }
        return tip;
    }
    if (role == Qt::UserRole) {
        switch (index.column()) {
            case NameCol: return row.name.toLower();
            case SizeCol: return e ? static_cast<qlonglong>(e->size) : 0ll;
            case TypeCol: return row.is_dir ? 0 : (e && e->is_symlink ? 1 : 2);
            case ModifiedCol: return e ? static_cast<qlonglong>(e->mtime) : 0ll;
            case ModeCol: return e ? static_cast<qulonglong>(e->mode) : 0ull;
        }
    }
    if (role == Qt::UserRole + 1) return row.is_dir;
    return {};
}

QVariant ArchiveModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
    switch (section) {
        case NameCol: return QStringLiteral("Name");
        case SizeCol: return QStringLiteral("Size");
        case TypeCol: return QStringLiteral("Type");
        case ModifiedCol: return QStringLiteral("Modified");
        case ModeCol: return QStringLiteral("Mode");
    }
    return {};
}

ArchiveProxyModel::ArchiveProxyModel(QObject* parent) : QSortFilterProxyModel(parent) {
    setSortRole(Qt::UserRole);
    setDynamicSortFilter(true);
}

bool ArchiveProxyModel::lessThan(const QModelIndex& left, const QModelIndex& right) const {
    if (sortColumn() == ArchiveModel::NameCol) {
        const bool ld = left.data(Qt::UserRole + 1).toBool();
        const bool rd = right.data(Qt::UserRole + 1).toBool();
        if (ld != rd) return ld; // folders first
        return left.data(Qt::UserRole).toString() < right.data(Qt::UserRole).toString();
    }
    QVariant l = left.data(Qt::UserRole);
    QVariant r = right.data(Qt::UserRole);
    if (l.typeId() == QMetaType::LongLong || l.typeId() == QMetaType::ULongLong) {
        const qlonglong lv = l.toLongLong();
        const qlonglong rv = r.toLongLong();
        if (lv != rv) return lv < rv;
        return left.row() < right.row();
    }
    return l.toString() < r.toString();
}
