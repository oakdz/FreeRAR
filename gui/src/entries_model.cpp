// FreeRAR GUI — archive entries list model (implementation)
// SPDX-License-Identifier: GPL-3.0-or-later

#include "entries_model.h"

#include <QDateTime>
#include <QFileInfo>
#include <QHash>

#include <algorithm>

namespace {

QString humanSize(quint64 bytes) {
    static const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB"};
    double v = static_cast<double>(bytes);
    int u = 0;
    while (v >= 1024.0 && u < 5) {
        v /= 1024.0;
        ++u;
    }
    if (u == 0) return QStringLiteral("%1 B").arg(bytes);
    return QStringLiteral("%1 %2").arg(v, 0, 'f', 1).arg(QString::fromLatin1(units[u]));
}

QString formatTime(qint64 t) {
    if (t <= 0) return QStringLiteral("-");
    return QDateTime::fromSecsSinceEpoch(t).toString(QStringLiteral("yyyy-MM-dd HH:mm"));
}

QString modeString(quint32 mode) {
    QString s = QStringLiteral("----------");
    const quint32 ft = mode & 0170000;
    if (ft == 0040000) s[0] = QLatin1Char('d');
    else if (ft == 0120000) s[0] = QLatin1Char('l');
    const char* rwx = "rwxrwxrwx";
    for (int i = 0; i < 9; ++i) {
        if (mode & (1u << (8 - i))) s[i + 1] = QLatin1Char(rwx[i]);
    }
    if (mode & 04000) s[3] = s[3] == QLatin1Char('x') ? QLatin1Char('s') : QLatin1Char('S');
    if (mode & 02000) s[6] = s[6] == QLatin1Char('x') ? QLatin1Char('s') : QLatin1Char('S');
    if (mode & 01000) s[9] = s[9] == QLatin1Char('x') ? QLatin1Char('t') : QLatin1Char('T');
    return s;
}

} // namespace

EntriesModel::EntriesModel(QObject* parent) : QAbstractListModel(parent) {}

void EntriesModel::setEntries(const QVector<EntryInfo>& entries) {
    beginResetModel();
    entries_ = entries;
    current_dir_.clear();
    search_.clear();
    rebuild();
    endResetModel();
}

void EntriesModel::clear() {
    beginResetModel();
    entries_.clear();
    rows_.clear();
    current_dir_.clear();
    search_.clear();
    endResetModel();
}

void EntriesModel::setView(const QString& dirPrefix, const QString& search) {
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

void EntriesModel::rebuild() {
    rows_.clear();
    if (search_.isEmpty()) rebuildFolder();
    else rebuildSearch();
    applySort();
}

void EntriesModel::sortBy(int column) {
    if (sort_column_ == column) {
        sort_asc_ = !sort_asc_;
    } else {
        sort_column_ = column;
        sort_asc_ = true;
    }
    beginResetModel();
    rebuild();
    endResetModel();
}

void EntriesModel::applySort() {
    if (sort_column_ < 0 || rows_.size() < 2) return;
    const int col = sort_column_;
    const bool asc = sort_asc_;
    auto keyText = [&](const Row& r) {
        if (col == 0) return r.name.toLower();
        if (col == 2) {
            const EntryInfo* e = (r.entryIndex >= 0 && r.entryIndex < entries_.size()) ? &entries_[r.entryIndex] : nullptr;
            if (r.isDir) return QStringLiteral("0");
            if (e && e->isSymlink) return QStringLiteral("1");
            return QStringLiteral("2");
        }
        if (col == 4) {
            const EntryInfo* e = (r.entryIndex >= 0 && r.entryIndex < entries_.size()) ? &entries_[r.entryIndex] : nullptr;
            return e ? modeString(e->mode) : QString();
        }
        return r.name.toLower();
    };
    auto keyNum = [&](const Row& r) -> qint64 {
        const EntryInfo* e = (r.entryIndex >= 0 && r.entryIndex < entries_.size()) ? &entries_[r.entryIndex] : nullptr;
        if (col == 1) return (e && !r.isDir) ? static_cast<qint64>(e->size) : 0;
        if (col == 3) return e ? static_cast<qint64>(e->mtime) : 0;
        return 0;
    };
    std::stable_sort(rows_.begin(), rows_.end(), [&](const Row& a, const Row& b) {
        if (a.isDir != b.isDir) return a.isDir; // folders always first
        bool less = false;
        if (col == 1 || col == 3) {
            const qint64 ka = keyNum(a), kb = keyNum(b);
            if (ka != kb) less = ka < kb;
            else less = a.name.toLower() < b.name.toLower();
        } else {
            const QString ka = keyText(a), kb = keyText(b);
            if (ka != kb) less = ka < kb;
            else less = a.name.toLower() < b.name.toLower();
        }
        return asc ? less : !less && (keyText(a) != keyText(b) || keyNum(a) != keyNum(b));
    });
}

void EntriesModel::rebuildSearch() {
    for (int i = 0; i < entries_.size(); ++i) {
        const auto& e = entries_[i];
        QString shown = e.path;
        while (shown.endsWith('/')) shown.chop(1);
        if (shown.isEmpty()) continue;
        if (!shown.contains(search_, Qt::CaseInsensitive)) continue;
        Row r;
        r.name = shown;
        r.fullPath = e.path;
        r.isDir = e.isDir;
        r.synthetic = false;
        r.entryIndex = i;
        rows_.push_back(r);
    }
}

void EntriesModel::rebuildFolder() {
    const QString& prefix = current_dir_;
    QHash<QString, int> dirRows;
    auto addDir = [&](const QString& name) -> int {
        auto it = dirRows.find(name);
        if (it != dirRows.end()) return it.value();
        Row r;
        r.name = name;
        r.fullPath = prefix + name + QLatin1Char('/');
        r.isDir = true;
        r.synthetic = true;
        r.entryIndex = -1;
        rows_.push_back(r);
        int idx = rows_.size() - 1;
        dirRows.insert(name, idx);
        return idx;
    };
    for (int i = 0; i < entries_.size(); ++i) {
        const auto& e = entries_[i];
        const QString& path = e.path;
        if (!path.startsWith(prefix)) continue;
        QString rel = path.mid(prefix.size());
        if (rel.isEmpty()) continue;
        int slash = rel.indexOf('/');
        if (slash >= 0) {
            QString child = rel.left(slash);
            if (child.isEmpty()) continue;
            int idx = addDir(child);
            if (slash == rel.size() - 1 && e.isDir) {
                rows_[idx].synthetic = false;
                rows_[idx].entryIndex = i;
            }
            continue;
        }
        if (e.isDir) {
            int idx = addDir(rel);
            rows_[idx].synthetic = false;
            rows_[idx].entryIndex = i;
            continue;
        }
        Row r;
        r.name = rel;
        r.fullPath = path;
        r.isDir = false;
        r.synthetic = false;
        r.entryIndex = i;
        rows_.push_back(r);
    }
}

const EntryInfo* EntriesModel::entryForPath(const QString& path) const {
    QString want = path;
    while (want.endsWith('/')) want.chop(1);
    for (const auto& e : entries_) {
        QString p = e.path;
        while (p.endsWith('/')) p.chop(1);
        if (e.path == path || p == want) return &e;
    }
    return nullptr;
}

int EntriesModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : rows_.size();
}

QHash<int, QByteArray> EntriesModel::roleNames() const {
    return {
        {NameRole, "name"},
        {PathRole, "path"},
        {SizeTextRole, "sizeText"},
        {SizeBytesRole, "sizeBytes"},
        {TypeRole, "typeText"},
        {ModifiedRole, "modified"},
        {ModeRole, "modeText"},
        {IsDirRole, "isDir"},
        {IsSymlinkRole, "isSymlink"},
        {IsEncryptedRole, "isEncrypted"},
        {IconKindRole, "iconKind"},
        {SyntheticRole, "synthetic"},
    };
}

QVariant EntriesModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= rows_.size()) return {};
    const Row& row = rows_[index.row()];
    int ei = row.entryIndex;
    const EntryInfo* e = (ei >= 0 && ei < entries_.size()) ? &entries_[ei] : nullptr;

    switch (role) {
        case NameRole:
            return row.isDir ? row.name + QLatin1Char('/') : row.name;
        case PathRole:
            return row.fullPath;
        case SizeTextRole:
            if (row.isDir || !e) return QString();
            return humanSize(static_cast<quint64>(e->size > 0 ? e->size : 0));
        case SizeBytesRole:
            return e ? static_cast<qlonglong>(e->size) : 0ll;
        case TypeRole:
            if (row.isDir) return QStringLiteral("Folder");
            if (!e) return QStringLiteral("File");
            if (e->isSymlink) return QStringLiteral("Symlink");
            if (e->isEncrypted) return QStringLiteral("Encrypted file");
            {
                QString suffix = QFileInfo(row.name).suffix().toUpper();
                return suffix.isEmpty() ? QStringLiteral("File") : suffix + QStringLiteral(" file");
            }
        case ModifiedRole:
            return e ? formatTime(e->mtime) : QStringLiteral("-");
        case ModeRole:
            if (!e) return row.isDir ? QStringLiteral("drwxr-xr-x") : QString();
            return modeString(e->mode);
        case IsDirRole:
            return row.isDir;
        case IsSymlinkRole:
            return e ? e->isSymlink : false;
        case IsEncryptedRole:
            return e ? e->isEncrypted : false;
        case IconKindRole:
            if (row.isDir) return 0;
            if (e && e->isSymlink) return 2;
            if (e && e->isEncrypted) return 3;
            return 1;
        case SyntheticRole:
            return row.synthetic;
        default:
            return {};
    }
}
