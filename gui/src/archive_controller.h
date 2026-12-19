// FreeRAR GUI — archive controller exposed to QML as `controller`
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <functional>

#include "entries_model.h"

class CoreBridge;
class Theme;

class ArchiveController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString archivePath READ archivePath NOTIFY archiveChanged)
    Q_PROPERTY(QString archiveName READ archiveName NOTIFY archiveChanged)
    Q_PROPERTY(QString title READ title NOTIFY archiveChanged)
    Q_PROPERTY(bool hasArchive READ hasArchive NOTIFY archiveChanged)
    Q_PROPERTY(QString currentDir READ currentDir NOTIFY navigationChanged)
    Q_PROPERTY(QString searchText READ searchText WRITE setSearchText NOTIFY navigationChanged)
    Q_PROPERTY(QVariantList breadcrumb READ breadcrumb NOTIFY navigationChanged)
    Q_PROPERTY(EntriesModel* entriesModel READ entriesModel CONSTANT)
    Q_PROPERTY(QString summary READ summary NOTIFY infoChanged)
    Q_PROPERTY(QVariantMap archiveInfo READ archiveInfo NOTIFY infoChanged)
    Q_PROPERTY(int encryptedCount READ encryptedCount NOTIFY infoChanged)
    Q_PROPERTY(QVariantList formats READ formats CONSTANT)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString progressText READ progressText NOTIFY progressChanged)
    Q_PROPERTY(QString busyTitle READ busyTitle NOTIFY busyChanged)
    Q_PROPERTY(QString selectedPath READ selectedPath NOTIFY selectionChanged)
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY selectionChanged)
    // Settings
    Q_PROPERTY(QString themeMode READ themeMode NOTIFY settingsChanged)
    Q_PROPERTY(bool compactMode READ compactMode NOTIFY settingsChanged)
    Q_PROPERTY(int defaultOverwrite READ defaultOverwrite NOTIFY settingsChanged)
    Q_PROPERTY(bool defaultPreserve READ defaultPreserve NOTIFY settingsChanged)
    Q_PROPERTY(bool defaultNoSymlinks READ defaultNoSymlinks NOTIFY settingsChanged)
    Q_PROPERTY(int maxEntries READ maxEntries NOTIFY settingsChanged)
    Q_PROPERTY(int maxTotalMb READ maxTotalMb NOTIFY settingsChanged)
    Q_PROPERTY(int maxFileMb READ maxFileMb NOTIFY settingsChanged)
    Q_PROPERTY(QVariantList recent READ recent NOTIFY recentChanged)
    Q_PROPERTY(int sortColumn READ sortColumn NOTIFY sortChanged)
    Q_PROPERTY(bool sortAscending READ sortAscending NOTIFY sortChanged)

public:
    ArchiveController(CoreBridge* bridge, Theme* theme, QObject* parent = nullptr);

    QString archivePath() const { return archive_path_; }
    QString archiveName() const { return archive_name_; }
    QString title() const;
    bool hasArchive() const { return !archive_path_.isEmpty(); }
    QString currentDir() const { return current_dir_; }
    QString searchText() const { return search_; }
    QVariantList breadcrumb() const;
    EntriesModel* entriesModel() { return model_; }
    QString summary() const { return summary_; }
    QVariantMap archiveInfo() const { return archive_info_; }
    int encryptedCount() const { return encrypted_count_; }
    QVariantList formats() const { return formats_; }
    bool busy() const { return busy_; }
    double progress() const { return progress_; }
    QString progressText() const { return progress_text_; }
    QString busyTitle() const { return busy_title_; }
    QString selectedPath() const { return selected_path_; }
    bool hasSelection() const { return !selected_path_.isEmpty(); }

    QString themeMode() const;
    bool compactMode() const;
    int defaultOverwrite() const;
    bool defaultPreserve() const;
    bool defaultNoSymlinks() const;
    int maxEntries() const;
    int maxTotalMb() const;
    int maxFileMb() const;
    QVariantList recent() const;

    Q_INVOKABLE void openArchive(const QString& path);
    Q_INVOKABLE void closeArchive();
    Q_INVOKABLE void navigate(const QString& dirPrefix);
    Q_INVOKABLE void goUp();
    Q_INVOKABLE void setSearchText(const QString& text);
    Q_INVOKABLE void selectEntry(const QString& path);
    Q_INVOKABLE void clearSelection();

    Q_INVOKABLE void requestPreview(const QString& path, const QString& password);
    Q_INVOKABLE void extract(const QString& destination, int overwritePolicy, bool selectedOnly,
                             bool preserve, bool noSymlinks, const QString& password);
    Q_INVOKABLE void testArchive(const QString& password);
    Q_INVOKABLE void createArchive(const QString& archivePath, const QString& format, int level,
                                   const QStringList& inputs, const QString& excludes,
                                   bool followSymlinks, const QString& password, bool zipcrypto);
    Q_INVOKABLE void extractEntryAs(const QString& entryPath, const QString& destFile, const QString& password);
    Q_INVOKABLE void openExtracted(const QString& entryPath, const QString& password);
    Q_INVOKABLE void cancel();

    // Classic archive-manager operations
    Q_INVOKABLE void extractHere(const QString& password);
    Q_INVOKABLE void extractToFolder(const QString& password);
    Q_INVOKABLE void addToArchive(const QStringList& paths, const QString& password);
    Q_INVOKABLE void deleteFromArchive(const QStringList& patterns, const QString& password);
    Q_INVOKABLE void checksumArchive();
    Q_INVOKABLE void sortEntries(int column);
    int sortColumn() const;
    bool sortAscending() const;

    Q_INVOKABLE void saveSettings(const QVariantMap& values);
    Q_INVOKABLE QString replaceArchiveExtension(const QString& path, const QString& newExtension) const;
    Q_INVOKABLE QString defaultDestination(const QString& overwriteMode) const;
    Q_INVOKABLE QString passwordStrength(const QString& password) const;

    // Built-in themed file browser (FileBrowserDialog.qml) helpers
    Q_INVOKABLE QVariantList locationPlaces() const;
    Q_INVOKABLE QVariantList listDirectory(const QString& path, bool showHidden) const;
    Q_INVOKABLE QString homePath() const;
    Q_INVOKABLE QString parentPath(const QString& path) const;
    Q_INVOKABLE QVariantList pathBreadcrumb(const QString& path) const;
    Q_INVOKABLE QString joinPath(const QString& dir, const QString& name) const;
    Q_INVOKABLE QString cleanPath(const QString& path) const;
    Q_INVOKABLE bool isArchiveName(const QString& name) const;

signals:
    void archiveChanged();
    void navigationChanged();
    void infoChanged();
    void selectionChanged();
    void busyChanged();
    void progressChanged();
    void settingsChanged();
    void recentChanged();
    void sortChanged();
    void message(const QString& kind, const QString& title, const QString& text);
    void previewReady(const QVariantMap& preview);
    void previewFailed(const QString& error);
    void passwordRequested(const QString& purpose, const QString& detail, bool wrongPassword);
    void archiveCreated(const QString& path);
    void extractFinished(bool ok, const QString& message);

private slots:
    void onProgress(quint64 done, quint64 total, int index, int count, const QString& current);

private:
    using DoneHandler = std::function<void(int, const QString&, const QString&)>;

    bool startTask(const QString& title, const QJsonObject& request, DoneHandler handler);
    void handleListResult(int code, const QString& json, const QString& error, const QString& path);
    void handleExtractResult(int code, const QString& json, const QString& error, const QString& dest);
    void handleTestResult(int code, const QString& json, const QString& error);
    void handlePreviewResult(int code, const QString& json, const QString& error, const QString& path, const QString& password);
    QVariantMap buildPreview(const QString& path, const QByteArray& bytes, bool truncated, quint64 fullSize) const;
    QString resolvedPassword(const QString& supplied) const { return supplied.isEmpty() ? archive_password_ : supplied; }
    int promptOverwrite(const QString& path, quint64 size);
    void addRecent(const QString& path);
    void clearArchiveState();
    bool computeDark() const;
    void refreshInfo(const QVector<EntryInfo>& entries);

    CoreBridge* bridge_ = nullptr;
    Theme* theme_ = nullptr;
    EntriesModel* model_ = nullptr;
    QString archive_path_;
    QString archive_name_;
    QString current_dir_;
    QString search_;
    QString selected_path_;
    QString summary_;
    QVariantMap archive_info_;
    int encrypted_count_ = 0;
    quint64 archive_size_ = 0;
    quint64 total_uncompressed_ = 0;
    QVariantList formats_;
    bool busy_ = false;
    double progress_ = 0.0;
    QString progress_text_;
    QString busy_title_;
    QString archive_password_; // cached in memory for the current archive only
    QString pendingAuthAction_;
    bool overwrite_all_ = false;

    // settings
    QString theme_mode_ = QStringLiteral("system");
    bool compact_mode_ = false;
    int default_overwrite_ = 0; // 0 ask, 1 overwrite, 2 skip, 3 rename
    bool default_preserve_ = true;
    bool default_no_symlinks_ = false;
    int max_entries_ = 0;
    int max_total_mb_ = 0;
    int max_file_mb_ = 0;
    QStringList recent_;
};
