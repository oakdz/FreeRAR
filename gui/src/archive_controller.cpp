// FreeRAR GUI — archive controller implementation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "archive_controller.h"

#include "core_bridge.h"
#include "theme.h"
#include "freerar_ffi.h"

#include <QAbstractButton>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QSet>
#include <QPushButton>
#include <QUrl>

namespace {

QJsonObject parseObj(const QString& json) {
    return QJsonDocument::fromJson(json.toUtf8()).object();
}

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

QString errorText(int code, const QJsonObject& obj, const QString& err) {
    QString m = obj.value(QStringLiteral("error")).toString();
    if (m.isEmpty()) m = err;
    if (m.isEmpty()) m = QStringLiteral("Operation failed (code %1)").arg(code);
    return m;
}

const QStringList& knownExtensions() {
    static const QStringList exts = {
        QStringLiteral(".tar.gz"), QStringLiteral(".tar.xz"), QStringLiteral(".tar.bz2"),
        QStringLiteral(".tar.zst"), QStringLiteral(".tar.lz4"), QStringLiteral(".tgz"),
        QStringLiteral(".txz"), QStringLiteral(".tbz2"), QStringLiteral(".tbz"),
        QStringLiteral(".tzst"), QStringLiteral(".tar"), QStringLiteral(".zip"),
        QStringLiteral(".7z"), QStringLiteral(".jar"), QStringLiteral(".cpio"),
        QStringLiteral(".ar"), QStringLiteral(".iso"), QStringLiteral(".xar"),
        QStringLiteral(".fr"),
        QStringLiteral(".gz"), QStringLiteral(".gzip"), QStringLiteral(".bz2"),
        QStringLiteral(".bzip2"), QStringLiteral(".xz"), QStringLiteral(".zst"),
        QStringLiteral(".zstd"), QStringLiteral(".lz4"),
    };
    return exts;
}

QString formatDescriptionForPath(const QString& path) {
    const QString lower = path.toLower();
    struct Entry { const char* ext; const char* desc; };
    static const Entry table[] = {
        {".tar.gz", "Gzip-compressed tar"}, {".tgz", "Gzip-compressed tar"},
        {".tar.xz", "XZ-compressed tar"}, {".txz", "XZ-compressed tar"},
        {".tar.bz2", "Bzip2-compressed tar"}, {".tbz2", "Bzip2-compressed tar"},
        {".tar.zst", "Zstandard-compressed tar"}, {".tzst", "Zstandard-compressed tar"},
        {".tar.lz4", "LZ4-compressed tar"}, {".tar", "Tar archive"},
        {".7z", "7-Zip archive"}, {".jar", "Java archive (JAR)"}, {".zip", "ZIP archive"},
        {".cpio", "Cpio archive"}, {".ar", "Unix ar archive"}, {".iso", "ISO 9660 image"},
        {".xar", "XAR archive"}, {".fr", "FreeRAR archive"}, {".gz", "Gzip-compressed file"}, {".bz2", "Bzip2-compressed file"},
        {".xz", "XZ-compressed file"}, {".zst", "Zstandard-compressed file"},
        {".lz4", "LZ4-compressed file"}, {".rar", "RAR archive"}, {".iso", "ISO image"},
    };
    for (const auto& e : table) {
        if (lower.endsWith(QLatin1String(e.ext))) return QString::fromLatin1(e.desc);
    }
    return QStringLiteral("Archive");
}

bool isTextExtension(const QString& suffix) {
    static const QSet<QString> exts = {
        "txt", "md", "markdown", "json", "xml", "csv", "tsv", "log", "ini", "cfg", "conf",
        "yaml", "yml", "toml", "html", "htm", "css", "js", "mjs", "ts", "tsx", "jsx", "c",
        "cpp", "cc", "h", "hpp", "rs", "py", "sh", "bash", "zsh", "bat", "ps1", "java",
        "kt", "go", "rb", "php", "sql", "properties", "gitignore", "dockerfile", "makefile",
        "cmake", "svg", "srt", "nfo", "readme", "tex", "diff", "patch", "env", "gradle",
    };
    return exts.contains(suffix);
}

QString hexDump(const QByteArray& bytes, int maxBytes) {
    const int n = qMin(bytes.size(), maxBytes);
    QString out;
    out.reserve((n / 16 + 1) * 78);
    for (int off = 0; off < n; off += 16) {
        out += QStringLiteral("%1  ").arg(off, 8, 16, QLatin1Char('0'));
        QString ascii;
        for (int i = 0; i < 16; ++i) {
            if (off + i < n) {
                const unsigned char c = static_cast<unsigned char>(bytes.at(off + i));
                out += QStringLiteral("%1 ").arg(c, 2, 16, QLatin1Char('0'));
                ascii += (c >= 32 && c < 127) ? QChar(static_cast<char>(c)) : QLatin1Char('.');
            } else {
                out += QStringLiteral("   ");
            }
            if (i == 7) out += QLatin1Char(' ');
        }
        out += QStringLiteral(" |%1|\n").arg(ascii);
    }
    return out;
}

} // namespace

ArchiveController::ArchiveController(CoreBridge* bridge, Theme* theme, QObject* parent)
    : QObject(parent), bridge_(bridge), theme_(theme), model_(new EntriesModel(this)) {
    QSettings s;
    theme_mode_ = s.value(QStringLiteral("appearance/theme"), QStringLiteral("system")).toString();
    if (theme_mode_ != QLatin1String("light") && theme_mode_ != QLatin1String("dark")) theme_mode_ = QStringLiteral("system");
    compact_mode_ = s.value(QStringLiteral("appearance/compact"), false).toBool();
    default_overwrite_ = s.value(QStringLiteral("extract/overwrite"), 0).toInt();
    if (default_overwrite_ < 0 || default_overwrite_ > 3) default_overwrite_ = 0;
    default_preserve_ = s.value(QStringLiteral("extract/preserve"), true).toBool();
    default_no_symlinks_ = s.value(QStringLiteral("extract/no_symlinks"), false).toBool();
    max_entries_ = qMax(0, s.value(QStringLiteral("security/max_entries"), 0).toInt());
    max_total_mb_ = qMax(0, s.value(QStringLiteral("security/max_total_mb"), 0).toInt());
    max_file_mb_ = qMax(0, s.value(QStringLiteral("security/max_file_mb"), 0).toInt());
    recent_ = s.value(QStringLiteral("recent/archives")).toStringList();

    theme_->setAppearance(computeDark(), compact_mode_);

    // Formats from the Rust core.
    const QByteArray fjson = QByteArray(fr_formats_json());
    const QJsonArray farr = QJsonDocument::fromJson(fjson).array();
    for (const QJsonValue& v : farr) {
        const QJsonObject o = v.toObject();
        QVariantMap m;
        m[QStringLiteral("id")] = o.value(QStringLiteral("name")).toString();
        m[QStringLiteral("name")] = o.value(QStringLiteral("name")).toString();
        m[QStringLiteral("extension")] = o.value(QStringLiteral("extension")).toString();
        m[QStringLiteral("description")] = o.value(QStringLiteral("description")).toString();
        m[QStringLiteral("singleFile")] = o.value(QStringLiteral("single_file")).toBool();
        m[QStringLiteral("encrypt")] = o.value(QStringLiteral("encrypt")).toBool();
        formats_.push_back(m);
    }

    connect(bridge_, &CoreBridge::progressChanged, this, &ArchiveController::onProgress);
    bridge_->setAskHandler([this](const QString& path, quint64 size) { return promptOverwrite(path, size); });
}

QString ArchiveController::title() const {
    return archive_name_.isEmpty() ? QStringLiteral("FreeRAR") : QStringLiteral("FreeRAR — %1").arg(archive_name_);
}

QVariantList ArchiveController::breadcrumb() const {
    QVariantList list;
    QVariantMap root;
    root[QStringLiteral("name")] = archive_name_.isEmpty() ? QStringLiteral("Archive") : archive_name_;
    root[QStringLiteral("path")] = QString();
    list.push_back(root);
    if (!current_dir_.isEmpty()) {
        QString acc;
        const QStringList parts = current_dir_.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        for (const QString& part : parts) {
            acc += part + QLatin1Char('/');
            QVariantMap m;
            m[QStringLiteral("name")] = part;
            m[QStringLiteral("path")] = acc;
            list.push_back(m);
        }
    }
    return list;
}

QString ArchiveController::themeMode() const { return theme_mode_; }
bool ArchiveController::compactMode() const { return compact_mode_; }
int ArchiveController::defaultOverwrite() const { return default_overwrite_; }
bool ArchiveController::defaultPreserve() const { return default_preserve_; }
bool ArchiveController::defaultNoSymlinks() const { return default_no_symlinks_; }
int ArchiveController::maxEntries() const { return max_entries_; }
int ArchiveController::maxTotalMb() const { return max_total_mb_; }
int ArchiveController::maxFileMb() const { return max_file_mb_; }
QVariantList ArchiveController::recent() const {
    QVariantList out;
    for (const QString& path : recent_) {
        QVariantMap m;
        QFileInfo fi(path);
        m[QStringLiteral("path")] = path;
        m[QStringLiteral("name")] = fi.fileName();
        m[QStringLiteral("dir")] = fi.absolutePath();
        out.push_back(m);
    }
    return out;
}

bool ArchiveController::computeDark() const {
    if (theme_mode_ == QLatin1String("dark")) return true;
    if (theme_mode_ == QLatin1String("light")) return false;
    static int cached = -1;
    if (cached < 0) cached = QGuiApplication::palette().color(QPalette::Window).lightness() < 128 ? 1 : 0;
    return cached == 1;
}

// ---- task plumbing ---------------------------------------------------------

bool ArchiveController::startTask(const QString& title, const QJsonObject& request, DoneHandler handler) {
    if (busy_ || !hasArchive() && request.value(QStringLiteral("op")).toString() != QLatin1String("create") && request.value(QStringLiteral("op")).toString() != QLatin1String("list")) {
        if (busy_) return false;
    }
    if (busy_) return false;
    busy_ = true;
    busy_title_ = title;
    progress_ = 0.0;
    progress_text_.clear();
    emit busyChanged();
    emit progressChanged();
    bridge_->start(request, [this, handler](int code, const QString& json, const QString& error) {
        busy_ = false;
        progress_ = 0.0;
        progress_text_.clear();
        emit busyChanged();
        emit progressChanged();
        if (handler) handler(code, json, error);
    });
    return true;
}

void ArchiveController::cancel() {
    if (busy_) bridge_->cancel();
}

void ArchiveController::onProgress(quint64 done, quint64 total, int index, int count, const QString& current) {
    if (!busy_) return;
    if (total > 0) {
        progress_ = qBound(0.0, static_cast<double>(done) / static_cast<double>(total), 1.0);
    } else if (count > 0) {
        progress_ = qBound(0.0, static_cast<double>(index) / static_cast<double>(count), 1.0);
    }
    if (!current.isEmpty()) {
        progress_text_ = count > 0 ? QStringLiteral("%1 — %2/%3").arg(current).arg(index).arg(count) : current;
    }
    emit progressChanged();
}

// ---- archive lifecycle -----------------------------------------------------

void ArchiveController::clearArchiveState() {
    archive_path_.clear();
    archive_name_.clear();
    current_dir_.clear();
    search_.clear();
    selected_path_.clear();
    summary_.clear();
    archive_info_.clear();
    encrypted_count_ = 0;
    archive_size_ = 0;
    total_uncompressed_ = 0;
    archive_password_.clear();
    model_->clear();
    emit archiveChanged();
    emit navigationChanged();
    emit selectionChanged();
    emit infoChanged();
}

void ArchiveController::openArchive(const QString& path) {
    if (busy_) return;
    QFileInfo fi(path);
    if (!fi.exists() || !fi.isFile()) {
        emit message(QStringLiteral("error"), QStringLiteral("Open Archive"),
                     QStringLiteral("File not found:\n%1").arg(path));
        return;
    }
    const QString abs = fi.absoluteFilePath();
    QJsonObject req;
    req[QStringLiteral("op")] = QStringLiteral("list");
    req[QStringLiteral("archive")] = abs;
    startTask(QStringLiteral("Opening archive"), req, [this, abs](int code, const QString& json, const QString& error) {
        handleListResult(code, json, error, abs);
    });
}

void ArchiveController::handleListResult(int code, const QString& json, const QString& error, const QString& path) {
    const QJsonObject obj = parseObj(json);
    if (code != 0 || !obj.value(QStringLiteral("ok")).toBool()) {
        emit message(QStringLiteral("error"), QStringLiteral("Open Archive"),
                     QStringLiteral("Could not open \"%1\":\n%2")
                         .arg(QFileInfo(path).fileName(), errorText(code, obj, error)));
        clearArchiveState();
        return;
    }
    QVector<EntryInfo> entries;
    const QJsonArray arr = obj.value(QStringLiteral("entries")).toArray();
    entries.reserve(arr.size());
    for (const QJsonValue& v : arr) {
        const QJsonObject o = v.toObject();
        EntryInfo e;
        e.path = o.value(QStringLiteral("path")).toString();
        e.size = static_cast<qint64>(o.value(QStringLiteral("size")).toDouble());
        e.mtime = static_cast<qint64>(o.value(QStringLiteral("mtime")).toDouble());
        e.mode = static_cast<quint32>(o.value(QStringLiteral("mode")).toDouble());
        e.isDir = o.value(QStringLiteral("is_dir")).toBool();
        e.isSymlink = o.value(QStringLiteral("is_symlink")).toBool();
        e.isEncrypted = o.value(QStringLiteral("is_encrypted")).toBool();
        e.symlink = o.value(QStringLiteral("symlink")).toString();
        entries.push_back(e);
    }
    QFileInfo fi(path);
    archive_path_ = fi.absoluteFilePath();
    archive_name_ = fi.fileName();
    archive_size_ = static_cast<quint64>(fi.size());
    archive_password_.clear();
    overwrite_all_ = false;
    selected_path_.clear();
    current_dir_.clear();
    search_.clear();
    refreshInfo(entries);
    model_->setEntries(entries);
    emit infoChanged();
    emit archiveChanged();
    emit navigationChanged();
    emit selectionChanged();
    addRecent(archive_path_);
}

void ArchiveController::refreshInfo(const QVector<EntryInfo>& entries) {
    int files = 0, dirs = 0, links = 0, enc = 0;
    quint64 total = 0;
    for (const EntryInfo& e : entries) {
        if (e.isDir) dirs++;
        else if (e.isSymlink) links++;
        else files++;
        if (e.isEncrypted) enc++;
        if (!e.isDir && e.size > 0) total += static_cast<quint64>(e.size);
    }
    encrypted_count_ = enc;
    total_uncompressed_ = total;
    QStringList parts;
    parts << QStringLiteral("%1 entries").arg(entries.size());
    if (files) parts << QStringLiteral("%1 files").arg(files);
    if (dirs) parts << QStringLiteral("%1 folders").arg(dirs);
    if (links) parts << QStringLiteral("%1 symlinks").arg(links);
    summary_ = QStringLiteral("%1  ·  %2 uncompressed").arg(parts.join(QStringLiteral(", ")), humanSize(total));

    QVariantMap info;
    info[QStringLiteral("name")] = archive_name_;
    info[QStringLiteral("path")] = archive_path_;
    info[QStringLiteral("format")] = formatDescriptionForPath(archive_path_);
    info[QStringLiteral("entries")] = entries.size();
    info[QStringLiteral("files")] = files;
    info[QStringLiteral("folders")] = dirs;
    info[QStringLiteral("symlinks")] = links;
    info[QStringLiteral("encrypted")] = enc;
    info[QStringLiteral("uncompressed")] = humanSize(total);
    info[QStringLiteral("compressed")] = humanSize(archive_size_);
    info[QStringLiteral("ratio")] = archive_size_ > 0
        ? QStringLiteral("%1%").arg(100.0 * static_cast<double>(total) / static_cast<double>(archive_size_), 0, 'f', 1)
        : QStringLiteral("-");
    info[QStringLiteral("protected")] = enc > 0;
    archive_info_ = info;
}

void ArchiveController::addRecent(const QString& path) {
    const QString abs = QFileInfo(path).absoluteFilePath();
    recent_.removeAll(abs);
    recent_.prepend(abs);
    while (recent_.size() > 12) recent_.removeLast();
    QSettings s;
    s.setValue(QStringLiteral("recent/archives"), recent_);
    emit recentChanged();
}

void ArchiveController::closeArchive() {
    if (busy_) return;
    clearArchiveState();
}

// ---- navigation ------------------------------------------------------------

void ArchiveController::navigate(const QString& dirPrefix) {
    if (archive_path_.isEmpty()) return;
    search_.clear();
    model_->setView(dirPrefix, QString());
    current_dir_ = model_->currentDir();
    emit navigationChanged();
}

void ArchiveController::goUp() {
    if (current_dir_.isEmpty()) return;
    QString trimmed = current_dir_;
    while (trimmed.endsWith('/')) trimmed.chop(1);
    int slash = trimmed.lastIndexOf('/');
    QString parent = slash < 0 ? QString() : trimmed.left(slash + 1);
    navigate(parent);
}

void ArchiveController::setSearchText(const QString& text) {
    if (search_ == text) return;
    search_ = text;
    if (!archive_path_.isEmpty()) model_->setView(current_dir_, search_);
    emit navigationChanged();
}

void ArchiveController::selectEntry(const QString& path) {
    if (selected_path_ == path) return;
    selected_path_ = path;
    emit selectionChanged();
}

void ArchiveController::clearSelection() {
    if (selected_path_.isEmpty()) return;
    selected_path_.clear();
    emit selectionChanged();
}

// ---- preview ---------------------------------------------------------------

void ArchiveController::requestPreview(const QString& path, const QString& password) {
    if (busy_ || archive_path_.isEmpty()) return;
    const QString pw = resolvedPassword(password);
    QJsonObject req;
    req[QStringLiteral("op")] = QStringLiteral("read_entry");
    req[QStringLiteral("archive")] = archive_path_;
    req[QStringLiteral("entry")] = path;
    req[QStringLiteral("max_bytes")] = static_cast<double>(64ll * 1024 * 1024);
    if (!pw.isEmpty()) req[QStringLiteral("password")] = pw;
    startTask(QStringLiteral("Loading preview"), req, [this, path, pw, password](int code, const QString& json, const QString& error) {
        handlePreviewResult(code, json, error, path, password);
        Q_UNUSED(pw);
    });
}

void ArchiveController::handlePreviewResult(int code, const QString& json, const QString& error, const QString& path, const QString& suppliedPassword) {
    const QJsonObject obj = parseObj(json);
    const int rcode = obj.contains(QStringLiteral("code")) ? obj.value(QStringLiteral("code")).toInt() : code;
    if (rcode == 5) {
        const bool tried = !suppliedPassword.isEmpty() || !archive_password_.isEmpty();
        if (!suppliedPassword.isEmpty()) archive_password_.clear();
        emit passwordRequested(QStringLiteral("preview"), path, tried);
        return;
    }
    if (code != 0 || !obj.value(QStringLiteral("ok")).toBool()) {
        emit previewFailed(errorText(rcode, obj, error));
        return;
    }
    const QString pw = resolvedPassword(suppliedPassword);
    if (!pw.isEmpty()) archive_password_ = pw;
    const QByteArray bytes = QByteArray::fromBase64(obj.value(QStringLiteral("data")).toString().toLatin1());
    const bool truncated = obj.value(QStringLiteral("truncated")).toBool();
    const quint64 full = static_cast<quint64>(obj.value(QStringLiteral("full_size")).toDouble());
    emit previewReady(buildPreview(path, bytes, truncated, full));
}

QVariantMap ArchiveController::buildPreview(const QString& path, const QByteArray& bytes, bool truncated, quint64 fullSize) const {
    QVariantMap map;
    const QFileInfo fi(path);
    const QString name = fi.fileName();
    const QString suffix = fi.suffix().toLower();
    const EntryInfo* e = model_->entryForPath(path);
    QString meta;
    QString typeText;
    if (e) {
        if (e->isDir) typeText = QStringLiteral("Folder");
        else if (e->isSymlink) typeText = QStringLiteral("Symlink");
        else if (e->isEncrypted) typeText = QStringLiteral("Encrypted file");
        else {
            QString s = QFileInfo(name).suffix().toUpper();
            typeText = s.isEmpty() ? QStringLiteral("File") : s + QStringLiteral(" file");
        }
        meta = QStringLiteral("%1 · %2 · %3").arg(humanSize(fullSize > 0 ? fullSize : static_cast<quint64>(bytes.size())), typeText,
                                                   QDateTime::fromSecsSinceEpoch(e->mtime).toString(QStringLiteral("yyyy-MM-dd HH:mm")));
    } else {
        meta = humanSize(fullSize > 0 ? fullSize : static_cast<quint64>(bytes.size()));
    }
    map[QStringLiteral("ok")] = true;
    map[QStringLiteral("name")] = name;
    map[QStringLiteral("path")] = path;
    map[QStringLiteral("meta")] = meta;
    map[QStringLiteral("fullSize")] = static_cast<double>(fullSize);
    map[QStringLiteral("sizeText")] = humanSize(fullSize > 0 ? fullSize : static_cast<quint64>(bytes.size()));
    map[QStringLiteral("truncated")] = truncated;
    map[QStringLiteral("isSymlink")] = e ? e->isSymlink : false;

    // Image?
    if (!bytes.isEmpty()) {
        QImage img;
        if (img.loadFromData(bytes)) {
            const QString dir = QDir::tempPath();
            const QString target = QDir(dir).filePath(
                QStringLiteral("freerar-preview-%1.%2").arg(static_cast<qulonglong>(qHash(archive_path_ + QLatin1Char('|') + path)), 0, 16)
                    .arg(suffix.isEmpty() ? QStringLiteral("img") : suffix));
            QFile out(target);
            if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                out.write(bytes);
                out.close();
                map[QStringLiteral("kind")] = QStringLiteral("image");
                map[QStringLiteral("imageUrl")] = QUrl::fromLocalFile(target).toString();
                map[QStringLiteral("imageWidth")] = img.width();
                map[QStringLiteral("imageHeight")] = img.height();
                return map;
            }
        }
    }

    // Text?
    const bool looksText = isTextExtension(suffix) ||
                           (bytes.size() <= 8 * 1024 * 1024 && bytes.size() > 0 &&
                            !bytes.left(4096).contains('\0'));
    if (looksText || bytes.isEmpty()) {
        const int cap = 2 * 1024 * 1024;
        const QByteArray slice = bytes.left(cap);
        QString text = QString::fromUtf8(slice);
        if (text.contains(QChar::ReplacementCharacter)) {
            text = QString::fromLatin1(slice);
        }
        map[QStringLiteral("kind")] = QStringLiteral("text");
        map[QStringLiteral("text")] = text;
        map[QStringLiteral("truncated")] = truncated || bytes.size() > cap;
        return map;
    }

    // Binary -> hex dump.
    const int cap = 256 * 1024;
    map[QStringLiteral("kind")] = QStringLiteral("hex");
    map[QStringLiteral("text")] = hexDump(bytes, cap);
    map[QStringLiteral("truncated")] = truncated || bytes.size() > cap;
    return map;
}

// ---- extract / test / create ----------------------------------------------

void ArchiveController::extract(const QString& destination, int overwritePolicy, bool selectedOnly,
                                bool preserve, bool noSymlinks, const QString& password) {
    if (busy_ || archive_path_.isEmpty()) return;
    if (overwritePolicy == 0) overwrite_all_ = false;
    QJsonObject req;
    req[QStringLiteral("op")] = QStringLiteral("extract");
    req[QStringLiteral("archive")] = archive_path_;
    req[QStringLiteral("destination")] = destination;
    const char* pol = overwritePolicy == 1 ? "overwrite" : overwritePolicy == 2 ? "skip" : overwritePolicy == 3 ? "rename" : "ask";
    req[QStringLiteral("overwrite")] = QString::fromLatin1(pol);
    req[QStringLiteral("preserve_permissions")] = preserve;
    req[QStringLiteral("preserve_times")] = preserve;
    req[QStringLiteral("no_symlinks")] = noSymlinks;
    if (selectedOnly && !selected_path_.isEmpty()) {
        QJsonArray include;
        include.append(QStringLiteral("=") + selected_path_);
        req[QStringLiteral("include")] = include;
    }
    const QString pw = resolvedPassword(password);
    if (!pw.isEmpty()) req[QStringLiteral("password")] = pw;
    if (max_entries_ > 0) req[QStringLiteral("max_entries")] = max_entries_;
    if (max_total_mb_ > 0) req[QStringLiteral("max_total_bytes")] = static_cast<double>(max_total_mb_) * 1024.0 * 1024.0;
    if (max_file_mb_ > 0) req[QStringLiteral("max_file_bytes")] = static_cast<double>(max_file_mb_) * 1024.0 * 1024.0;
    startTask(QStringLiteral("Extracting"), req, [this, destination, pw](int code, const QString& json, const QString& error) {
        if (code == 0) {
            const QJsonObject obj = parseObj(json);
            if (obj.value(QStringLiteral("ok")).toBool() && !pw.isEmpty()) archive_password_ = pw;
        }
        handleExtractResult(code, json, error, destination);
    });
}

void ArchiveController::handleExtractResult(int code, const QString& json, const QString& error, const QString& dest) {
    const QJsonObject obj = parseObj(json);
    const bool cancelled = obj.value(QStringLiteral("cancelled")).toBool();
    if (code != 0 || !obj.value(QStringLiteral("ok")).toBool() || cancelled) {
        QString msg;
        if (cancelled || error == QLatin1String("Cancelled")) msg = QStringLiteral("Extraction cancelled");
        else msg = errorText(code, obj, error);
        emit extractFinished(false, msg);
        emit message(cancelled ? QStringLiteral("info") : QStringLiteral("error"),
                     cancelled ? QStringLiteral("Extraction") : QStringLiteral("Extraction failed"), msg);
        return;
    }
    const int entries = obj.value(QStringLiteral("entries")).toInt();
    const int skipped = obj.value(QStringLiteral("skipped")).toInt();
    const quint64 bytes = static_cast<quint64>(obj.value(QStringLiteral("bytes")).toDouble());
    QString text = QStringLiteral("Extracted %1 entries (%2) to %3").arg(entries).arg(humanSize(bytes), QDir::toNativeSeparators(dest));
    if (skipped > 0) text += QStringLiteral(" — %1 skipped").arg(skipped);
    emit extractFinished(true, text);
    emit message(QStringLiteral("info"), QStringLiteral("Extraction complete"), text);
}

void ArchiveController::testArchive(const QString& password) {
    if (busy_ || archive_path_.isEmpty()) return;
    const QString pw = resolvedPassword(password);
    QJsonObject req;
    req[QStringLiteral("op")] = QStringLiteral("test");
    req[QStringLiteral("archive")] = archive_path_;
    if (!pw.isEmpty()) req[QStringLiteral("password")] = pw;
    startTask(QStringLiteral("Testing archive"), req, [this, pw, supplied = password](int code, const QString& json, const QString& error) {
        const QJsonObject obj = parseObj(json);
        if (code == 5) {
            if (!supplied.isEmpty()) archive_password_.clear();
            emit passwordRequested(QStringLiteral("test"), QString(), !supplied.isEmpty());
            return;
        }
        if (code != 0 || !obj.value(QStringLiteral("ok")).toBool()) {
            emit message(QStringLiteral("error"), QStringLiteral("Test failed"), errorText(code, obj, error));
            return;
        }
        if (!pw.isEmpty()) archive_password_ = pw;
        const int entries = obj.value(QStringLiteral("entries")).toInt();
        const quint64 bytes = static_cast<quint64>(obj.value(QStringLiteral("bytes")).toDouble());
        emit message(QStringLiteral("info"), QStringLiteral("Test passed"),
                     QStringLiteral("Integrity check passed.\n\n%1 entries, %2 of data checked.")
                         .arg(entries).arg(humanSize(bytes)));
    });
}

void ArchiveController::createArchive(const QString& archivePath, const QString& format, int level,
                                      const QStringList& inputs, const QString& excludes,
                                      bool followSymlinks, const QString& password, bool zipcrypto) {
    if (busy_) return;
    QJsonObject req;
    req[QStringLiteral("op")] = QStringLiteral("create");
    req[QStringLiteral("archive")] = archivePath;
    req[QStringLiteral("format")] = format;
    req[QStringLiteral("level")] = qBound(0, level, 9);
    req[QStringLiteral("follow_symlinks")] = followSymlinks;
    QJsonArray inArr;
    for (const QString& s : inputs) inArr.append(s);
    req[QStringLiteral("inputs")] = inArr;
    QJsonArray exArr;
    const QStringList parts = excludes.split(QRegularExpression(QStringLiteral("[,;]")), Qt::SkipEmptyParts);
    for (const QString& p : parts) {
        const QString t = p.trimmed();
        if (!t.isEmpty()) exArr.append(t);
    }
    if (!exArr.isEmpty()) req[QStringLiteral("exclude")] = exArr;
    if (!password.isEmpty()) {
        req[QStringLiteral("password")] = password;
        req[QStringLiteral("crypto")] = zipcrypto ? QStringLiteral("zipcrypto") : QStringLiteral("aes256");
    }
    startTask(QStringLiteral("Creating archive"), req, [this, archivePath](int code, const QString& json, const QString& error) {
        const QJsonObject obj = parseObj(json);
        if (code != 0 || !obj.value(QStringLiteral("ok")).toBool()) {
            emit message(QStringLiteral("error"), QStringLiteral("Create Archive"), errorText(code, obj, error));
            return;
        }
        const int entries = obj.value(QStringLiteral("entries")).toInt();
        const quint64 bytes = static_cast<quint64>(obj.value(QStringLiteral("bytes")).toDouble());
        emit message(QStringLiteral("info"), QStringLiteral("Archive created"),
                     QStringLiteral("Created %1 (%2 entries, %3)")
                         .arg(QFileInfo(archivePath).fileName()).arg(entries).arg(humanSize(bytes)));
        emit archiveCreated(archivePath);
        openArchive(archivePath);
    });
}

void ArchiveController::extractEntryAs(const QString& entryPath, const QString& destFile, const QString& password) {
    if (busy_) return;
    const QString pw = resolvedPassword(password);
    QJsonObject req;
    req[QStringLiteral("op")] = QStringLiteral("extract_entry_to");
    req[QStringLiteral("archive")] = archive_path_;
    req[QStringLiteral("entry")] = entryPath;
    req[QStringLiteral("dest_file")] = destFile;
    if (!pw.isEmpty()) req[QStringLiteral("password")] = pw;
    startTask(QStringLiteral("Extracting entry"), req, [this, destFile, pw](int code, const QString& json, const QString& error) {
        const QJsonObject obj = parseObj(json);
        if (code != 0 || !obj.value(QStringLiteral("ok")).toBool()) {
            emit message(QStringLiteral("error"), QStringLiteral("Extract failed"), errorText(code, obj, error));
            return;
        }
        if (!pw.isEmpty()) archive_password_ = pw;
        emit message(QStringLiteral("info"), QStringLiteral("Entry extracted"),
                     QStringLiteral("Saved to %1").arg(QDir::toNativeSeparators(destFile)));
    });
}

void ArchiveController::openExtracted(const QString& entryPath, const QString& password) {
    if (busy_) return;
    const QString pw = resolvedPassword(password);
    const QString dir = QDir(QDir::tempPath()).filePath(
        QStringLiteral("freerar-preview-%1").arg(static_cast<qulonglong>(qHash(archive_path_ + QLatin1Char('|') + entryPath)), 0, 16));
    QDir().mkpath(dir);
    const QString dest = QDir(dir).filePath(QFileInfo(entryPath).fileName());
    QJsonObject req;
    req[QStringLiteral("op")] = QStringLiteral("extract_entry_to");
    req[QStringLiteral("archive")] = archive_path_;
    req[QStringLiteral("entry")] = entryPath;
    req[QStringLiteral("dest_file")] = dest;
    if (!pw.isEmpty()) req[QStringLiteral("password")] = pw;
    startTask(QStringLiteral("Opening file"), req, [this, dest](int code, const QString& json, const QString& error) {
        const QJsonObject obj = parseObj(json);
        if (code != 0 || !obj.value(QStringLiteral("ok")).toBool()) {
            emit message(QStringLiteral("error"), QStringLiteral("Open failed"), errorText(code, obj, error));
            return;
        }
        QDesktopServices::openUrl(QUrl::fromLocalFile(dest));
    });
}

// ---- overwrite prompt ------------------------------------------------------

int ArchiveController::promptOverwrite(const QString& path, quint64 size) {
    if (overwrite_all_) return 0;
    QMessageBox box;
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(QStringLiteral("File Already Exists"));
    box.setText(QStringLiteral("\"%1\" already exists in the destination.").arg(QFileInfo(path).fileName()));
    box.setInformativeText(QStringLiteral("Existing file: %1 (%2)\nDo you want to replace it?")
                               .arg(QDir::toNativeSeparators(path), humanSize(size)));
    QAbstractButton* overwrite = box.addButton(QStringLiteral("Overwrite"), QMessageBox::AcceptRole);
    QAbstractButton* rename = box.addButton(QStringLiteral("Rename"), QMessageBox::ActionRole);
    QAbstractButton* skip = box.addButton(QStringLiteral("Skip"), QMessageBox::RejectRole);
    QAbstractButton* all = box.addButton(QStringLiteral("Overwrite All"), QMessageBox::YesRole);
    box.setDefaultButton(qobject_cast<QPushButton*>(skip));
    box.exec();
    QAbstractButton* clicked = box.clickedButton();
    if (clicked == overwrite) return 0;
    if (clicked == all) {
        overwrite_all_ = true;
        return 0;
    }
    if (clicked == rename) return 2;
    return 1;
}

// ---- settings --------------------------------------------------------------

void ArchiveController::saveSettings(const QVariantMap& values) {
    if (values.contains(QStringLiteral("theme"))) {
        const QString t = values.value(QStringLiteral("theme")).toString();
        if (t == QLatin1String("light") || t == QLatin1String("dark") || t == QLatin1String("system")) theme_mode_ = t;
    }
    if (values.contains(QStringLiteral("compact"))) compact_mode_ = values.value(QStringLiteral("compact")).toBool();
    if (values.contains(QStringLiteral("defaultOverwrite"))) {
        default_overwrite_ = values.value(QStringLiteral("defaultOverwrite")).toInt();
        if (default_overwrite_ < 0 || default_overwrite_ > 3) default_overwrite_ = 0;
    }
    if (values.contains(QStringLiteral("preserveAttrs"))) default_preserve_ = values.value(QStringLiteral("preserveAttrs")).toBool();
    if (values.contains(QStringLiteral("noSymlinks"))) default_no_symlinks_ = values.value(QStringLiteral("noSymlinks")).toBool();
    if (values.contains(QStringLiteral("maxEntries"))) max_entries_ = qMax(0, values.value(QStringLiteral("maxEntries")).toInt());
    if (values.contains(QStringLiteral("maxTotalMb"))) max_total_mb_ = qMax(0, values.value(QStringLiteral("maxTotalMb")).toInt());
    if (values.contains(QStringLiteral("maxFileMb"))) max_file_mb_ = qMax(0, values.value(QStringLiteral("maxFileMb")).toInt());

    QSettings s;
    s.setValue(QStringLiteral("appearance/theme"), theme_mode_);
    s.setValue(QStringLiteral("appearance/compact"), compact_mode_);
    s.setValue(QStringLiteral("extract/overwrite"), default_overwrite_);
    s.setValue(QStringLiteral("extract/preserve"), default_preserve_);
    s.setValue(QStringLiteral("extract/no_symlinks"), default_no_symlinks_);
    s.setValue(QStringLiteral("security/max_entries"), max_entries_);
    s.setValue(QStringLiteral("security/max_total_mb"), max_total_mb_);
    s.setValue(QStringLiteral("security/max_file_mb"), max_file_mb_);
    s.sync();

    theme_->setAppearance(computeDark(), compact_mode_);
    emit settingsChanged();
}

QString ArchiveController::replaceArchiveExtension(const QString& path, const QString& newExtension) const {
    const QString lower = path.toLower();
    for (const QString& ext : knownExtensions()) {
        if (lower.endsWith(ext) && lower.size() > ext.size()) {
            return path.left(path.size() - ext.size()) + newExtension;
        }
    }
    const QString file = QFileInfo(path).fileName();
    if (!file.contains(QLatin1Char('.'))) return path + newExtension;
    return path;
}

QString ArchiveController::defaultDestination(const QString& overwriteMode) const {
    Q_UNUSED(overwriteMode);
    if (archive_path_.isEmpty()) return QDir::homePath();
    const QString lower = archive_path_.toLower();
    for (const QString& ext : knownExtensions()) {
        if (lower.endsWith(ext) && lower.size() > ext.size()) {
            return archive_path_.left(archive_path_.size() - ext.size());
        }
    }
    return archive_path_ + QStringLiteral("_extracted");
}

QString ArchiveController::passwordStrength(const QString& password) const {
    if (password.isEmpty()) return QStringLiteral("No password");
    int score = 0;
    if (password.size() >= 8) score++;
    if (password.size() >= 12) score++;
    if (password.size() >= 16) score++;
    bool lower = false, upper = false, digit = false, symbol = false;
    for (QChar c : password) {
        if (c.isLower()) lower = true;
        else if (c.isUpper()) upper = true;
        else if (c.isDigit()) digit = true;
        else symbol = true;
    }
    score += (lower ? 1 : 0) + (upper ? 1 : 0) + (digit ? 1 : 0) + (symbol ? 1 : 0);
    if (score <= 2) return QStringLiteral("Weak");
    if (score <= 4) return QStringLiteral("Fair");
    if (score <= 6) return QStringLiteral("Good");
    return QStringLiteral("Strong");
}


// ---- built-in file browser helpers ----------------------------------------

QVariantList ArchiveController::locationPlaces() const {
    QVariantList out;
    auto add = [&](const QString& name, const QString& glyph, QStandardPaths::StandardLocation loc) {
        const QString p = QStandardPaths::writableLocation(loc);
        if (p.isEmpty() || !QFileInfo(p).isDir()) return;
        QVariantMap m;
        m[QStringLiteral("name")] = name;
        m[QStringLiteral("glyph")] = glyph;
        m[QStringLiteral("path")] = QDir::cleanPath(p);
        out.push_back(m);
    };
    add(QStringLiteral("Home"), QStringLiteral("H"), QStandardPaths::HomeLocation);
    add(QStringLiteral("Desktop"), QStringLiteral("D"), QStandardPaths::DesktopLocation);
    add(QStringLiteral("Documents"), QStringLiteral("O"), QStandardPaths::DocumentsLocation);
    add(QStringLiteral("Downloads"), QStringLiteral("W"), QStandardPaths::DownloadLocation);
    add(QStringLiteral("Pictures"), QStringLiteral("P"), QStandardPaths::PicturesLocation);
    add(QStringLiteral("Music"), QStringLiteral("M"), QStandardPaths::MusicLocation);
#ifdef Q_OS_WIN
    const QFileInfoList drives = QDir::drives();
    for (const QFileInfo& d : drives) {
        const QString root = QDir::cleanPath(d.absoluteFilePath());
        QVariantMap m;
        m[QStringLiteral("name")] = QDir::toNativeSeparators(root);
        m[QStringLiteral("glyph")] = QStringLiteral("V");
        m[QStringLiteral("path")] = root;
        out.push_back(m);
    }
#else
    {
        QVariantMap m;
        m[QStringLiteral("name")] = QStringLiteral("Filesystem root");
        m[QStringLiteral("glyph")] = QStringLiteral("/");
        m[QStringLiteral("path")] = QStringLiteral("/");
        out.push_back(m);
    }
#endif
    return out;
}

QString ArchiveController::homePath() const {
    return QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::HomeLocation));
}

QVariantList ArchiveController::listDirectory(const QString& path, bool showHidden) const {
    QVariantList out;
    QDir dir(path);
    if (!dir.exists()) return out;
    QDir::Filters filters = QDir::AllEntries | QDir::NoDotAndDotDot;
    if (showHidden) filters |= QDir::Hidden;
    const QFileInfoList infos = dir.entryInfoList(filters, QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);
    out.reserve(infos.size());
    for (const QFileInfo& fi : infos) {
        QVariantMap m;
        const QString abs = QDir::cleanPath(fi.absoluteFilePath());
        m[QStringLiteral("name")] = fi.fileName();
        m[QStringLiteral("path")] = abs;
        m[QStringLiteral("isDir")] = fi.isDir();
        m[QStringLiteral("isSymlink")] = fi.isSymLink();
        m[QStringLiteral("hidden")] = fi.fileName().startsWith(QLatin1Char('.'));
        m[QStringLiteral("sizeBytes")] = static_cast<qlonglong>(fi.isDir() ? 0 : fi.size());
        m[QStringLiteral("sizeText")] = fi.isDir() ? QString() : humanSize(static_cast<quint64>(qMax<qint64>(0, fi.size())));
        m[QStringLiteral("modified")] = fi.lastModified().toString(QStringLiteral("yyyy-MM-dd HH:mm"));
        out.push_back(m);
    }
    return out;
}

QString ArchiveController::parentPath(const QString& path) const {
    if (path.isEmpty()) return QString();
    QDir d(path);
    if (!d.cdUp()) return QString();
    return QDir::cleanPath(d.absolutePath());
}

QVariantList ArchiveController::pathBreadcrumb(const QString& path) const {
    QVariantList out;
    QString norm = QDir::cleanPath(path);
    norm.replace('\\', '/');
    if (norm.isEmpty()) return out;
    QString rootPath;
    QString rest = norm;
    if (norm.startsWith('/')) {
        rootPath = QStringLiteral("/");
        rest = norm.mid(1);
    } else if (norm.size() >= 2 && norm[1] == QLatin1Char(':')) {
        rootPath = norm.left(2) + QLatin1Char('/');
        rest = norm.mid(3);
    }
    if (!rootPath.isEmpty()) {
        QVariantMap root;
        root[QStringLiteral("name")] = rootPath == QLatin1String("/") ? QStringLiteral("/") : rootPath.left(2);
        root[QStringLiteral("path")] = rootPath;
        out.push_back(root);
    }
    QString acc = rootPath;
    const QStringList parts = rest.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString& part : parts) {
        if (!acc.endsWith('/')) acc += QLatin1Char('/');
        acc += part;
        QVariantMap m;
        m[QStringLiteral("name")] = part;
        m[QStringLiteral("path")] = QDir::cleanPath(acc);
        out.push_back(m);
    }
    return out;
}

QString ArchiveController::joinPath(const QString& dir, const QString& name) const {
    return QDir::cleanPath(QDir(dir).filePath(name));
}

QString ArchiveController::cleanPath(const QString& path) const {
    return QDir::cleanPath(path);
}

bool ArchiveController::isArchiveName(const QString& name) const {
    const QString lower = name.toLower();
    static const QStringList exts = {
        QStringLiteral(".tar.gz"), QStringLiteral(".tar.xz"), QStringLiteral(".tar.bz2"),
        QStringLiteral(".tar.zst"), QStringLiteral(".tar.lz4"), QStringLiteral(".tgz"),
        QStringLiteral(".txz"), QStringLiteral(".tbz2"), QStringLiteral(".tbz"), QStringLiteral(".tzst"),
        QStringLiteral(".tar"), QStringLiteral(".zip"), QStringLiteral(".7z"), QStringLiteral(".jar"),
        QStringLiteral(".cpio"), QStringLiteral(".ar"), QStringLiteral(".iso"), QStringLiteral(".xar"),
        QStringLiteral(".gz"), QStringLiteral(".gzip"), QStringLiteral(".bz2"), QStringLiteral(".bzip2"),
        QStringLiteral(".xz"), QStringLiteral(".zst"), QStringLiteral(".zstd"), QStringLiteral(".lz4"),
        QStringLiteral(".rar"), QStringLiteral(".cab"), QStringLiteral(".lha"), QStringLiteral(".lzh"),
        QStringLiteral(".deb"), QStringLiteral(".rpm"), QStringLiteral(".apk"), QStringLiteral(".war"),
        QStringLiteral(".epub"), QStringLiteral(".odt"), QStringLiteral(".docx"), QStringLiteral(".xlsx"),
        QStringLiteral(".pptx"), QStringLiteral(".lzma"), QStringLiteral(".lzip"), QStringLiteral(".lz"),
        QStringLiteral(".z"), QStringLiteral(".zipx"), QStringLiteral(".001"),
    };
    for (const QString& ext : exts) {
        if (lower.endsWith(ext)) return true;
    }
    return false;
}


// ---- classic archive-manager operations ------------------------------------

int ArchiveController::sortColumn() const {
    return model_->sortColumn();
}

bool ArchiveController::sortAscending() const {
    return model_->sortAscending();
}

void ArchiveController::sortEntries(int column) {
    if (busy_) return;
    model_->sortBy(column);
    emit sortChanged();
}

void ArchiveController::extractHere(const QString& password) {
    if (busy_ || archive_path_.isEmpty()) return;
    const QString dest = QFileInfo(archive_path_).absolutePath();
    extract(dest, 0, false, default_preserve_, default_no_symlinks_, password);
}

void ArchiveController::extractToFolder(const QString& password) {
    if (busy_ || archive_path_.isEmpty()) return;
    const QString dest = defaultDestination(QString());
    extract(dest, 0, false, default_preserve_, default_no_symlinks_, password);
}

void ArchiveController::addToArchive(const QStringList& paths, const QString& password) {
    if (busy_ || archive_path_.isEmpty() || paths.isEmpty()) return;
    const QString pw = resolvedPassword(password);
    QJsonObject req;
    req[QStringLiteral("op")] = QStringLiteral("add");
    req[QStringLiteral("archive")] = archive_path_;
    QJsonArray arr;
    for (const QString& p : paths) arr.append(p);
    req[QStringLiteral("inputs")] = arr;
    if (!pw.isEmpty()) req[QStringLiteral("password")] = pw;
    pendingAuthAction_ = QStringLiteral("add");
    startTask(QStringLiteral("Adding to archive"), req, [this, pw](int code, const QString& json, const QString& error) {
        const QJsonObject obj = parseObj(json);
        if (code == 5) {
            if (!pw.isEmpty()) archive_password_.clear();
            emit passwordRequested(QStringLiteral("unlock"), QString(), !pw.isEmpty());
            return;
        }
        if (code != 0 || !obj.value(QStringLiteral("ok")).toBool()) {
            emit message(QStringLiteral("error"), QStringLiteral("Add to Archive"), errorText(code, obj, error));
            return;
        }
        if (!pw.isEmpty()) archive_password_ = pw;
        const int entries = obj.value(QStringLiteral("entries")).toInt();
        const quint64 bytes = static_cast<quint64>(obj.value(QStringLiteral("bytes")).toDouble());
        emit message(QStringLiteral("info"), QStringLiteral("Added to archive"),
                     QStringLiteral("The archive now has %1 entries (%2).").arg(entries).arg(humanSize(bytes)));
        pendingAuthAction_.clear();
        openArchive(archive_path_);
    });
}

void ArchiveController::deleteFromArchive(const QStringList& patterns, const QString& password) {
    if (busy_ || archive_path_.isEmpty() || patterns.isEmpty()) return;
    const QString pw = resolvedPassword(password);
    QJsonObject req;
    req[QStringLiteral("op")] = QStringLiteral("delete");
    req[QStringLiteral("archive")] = archive_path_;
    QJsonArray arr;
    for (const QString& p : patterns) {
        QString pat = p;
        if (pat.startsWith(QLatin1Char('='))) {
            QString lit = pat.mid(1);
            while (lit.endsWith('/')) lit.chop(1);
            pat = QStringLiteral("=") + lit;
        }
        arr.append(pat);
    }
    req[QStringLiteral("patterns")] = arr;
    if (!pw.isEmpty()) req[QStringLiteral("password")] = pw;
    pendingAuthAction_ = QStringLiteral("delete");
    startTask(QStringLiteral("Deleting from archive"), req, [this, pw](int code, const QString& json, const QString& error) {
        const QJsonObject obj = parseObj(json);
        if (code == 5) {
            if (!pw.isEmpty()) archive_password_.clear();
            emit passwordRequested(QStringLiteral("unlock"), QString(), !pw.isEmpty());
            return;
        }
        if (code != 0 || !obj.value(QStringLiteral("ok")).toBool()) {
            emit message(QStringLiteral("error"), QStringLiteral("Delete from Archive"), errorText(code, obj, error));
            return;
        }
        if (!pw.isEmpty()) archive_password_ = pw;
        const int removed = obj.value(QStringLiteral("skipped")).toInt();
        const int remain = obj.value(QStringLiteral("entries")).toInt();
        emit message(QStringLiteral("info"), QStringLiteral("Deleted from archive"),
                     QStringLiteral("Deleted %1 entries. %2 remain.").arg(removed).arg(remain));
        pendingAuthAction_.clear();
        openArchive(archive_path_);
    });
}

void ArchiveController::checksumArchive() {
    if (busy_ || archive_path_.isEmpty()) return;
    QJsonObject req;
    req[QStringLiteral("op")] = QStringLiteral("hash");
    req[QStringLiteral("archive")] = archive_path_;
    startTask(QStringLiteral("Computing SHA-256"), req, [this](int code, const QString& json, const QString& error) {
        const QJsonObject obj = parseObj(json);
        if (code != 0 || !obj.value(QStringLiteral("ok")).toBool()) {
            emit message(QStringLiteral("error"), QStringLiteral("Checksum"), errorText(code, obj, error));
            return;
        }
        emit message(QStringLiteral("info"), QStringLiteral("SHA-256"),
                     QStringLiteral("%1\n\n%2").arg(obj.value(QStringLiteral("sha256")).toString(),
                                                       QFileInfo(archive_path_).fileName()));
    });
}
