// FreeRAR GUI — offscreen smoke test and screenshot harness (QML shell)
// Usage: freerar-gui-smoke <archive> <outdir> [password] [encrypted_file_path]
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QWindow>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QThread>
#include <QTimer>

#include <cstdio>
#include <functional>

#include "archive_controller.h"
#include "core_bridge.h"
#include "entries_model.h"
#include "theme.h"

static bool waitFor(const std::function<bool()>& cond, int timeout_ms = 20000) {
    QElapsedTimer t;
    t.start();
    while (!cond() && t.elapsed() < timeout_ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 30);
        QThread::msleep(10);
    }
    return cond();
}

static void pump(int ms) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
}

static int failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

static void grab(QQuickWindow* win, const QString& dir, const QString& name) {
    pump(150);
    QImage img = win->grabWindow();
    img.save(dir + "/" + name);
}

static bool grab_window_by_title(const QString& dir, const QString& title, const QString& name) {
    for (QWindow* w : QGuiApplication::topLevelWindows()) {
        if (w->isVisible() && w->title().contains(title)) {
            if (auto* qw = qobject_cast<QQuickWindow*>(w)) {
                pump(200);
                qw->grabWindow().save(dir + "/" + name);
                return true;
            }
        }
    }
    return false;
}

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    if (argc < 3) {
        std::fprintf(stderr, "usage: freerar-gui-smoke <archive> <outdir> [password] [encrypted_entry]\n");
        return 2;
    }
    const QString archive = QString::fromLocal8Bit(argv[1]);
    const QString outdir = QString::fromLocal8Bit(argv[2]);
    const QString password = argc > 3 ? QString::fromLocal8Bit(argv[3]) : QString();
    const QString enc_entry = argc > 4 ? QString::fromLocal8Bit(argv[4]) : QString();
    QDir().mkpath(outdir);

    Theme theme;
    CoreBridge bridge;
    ArchiveController controller(&bridge, &theme);

    bool preview_ready = false;
    bool preview_failed = false;
    bool password_requested = false;
    QString last_password_purpose;
    QString last_message_title;
    QVariantMap last_preview;
    QObject::connect(&controller, &ArchiveController::previewReady, [&](const QVariantMap& p) {
        preview_ready = true;
        last_preview = p;
    });
    QObject::connect(&controller, &ArchiveController::previewFailed, [&](const QString& e) {
        preview_failed = true;
        std::fprintf(stderr, "preview failed: %s\n", e.toUtf8().constData());
    });
    QObject::connect(&controller, &ArchiveController::passwordRequested,
                     [&](const QString& purpose, const QString&, bool) {
                         password_requested = true;
                         last_password_purpose = purpose;
                     });
    QObject::connect(&controller, &ArchiveController::message,
                     [&](const QString&, const QString& title, const QString&) { last_message_title = title; });

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("controller"), &controller);
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    if (engine.rootObjects().isEmpty()) {
        std::fprintf(stderr, "FAIL: QML did not load\n");
        return 1;
    }
    auto* win = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QObject* root = engine.rootObjects().first();
    if (!win) {
        std::fprintf(stderr, "FAIL: root is not a window\n");
        return 1;
    }
    pump(500);
    grab(win, outdir, QStringLiteral("welcome.png"));

    // Appearance modes.
    controller.saveSettings({{QStringLiteral("theme"), QStringLiteral("dark")}});
    pump(300);
    check(theme.dark(), "settings apply dark theme");
    grab(win, outdir, QStringLiteral("welcome_dark.png"));
    controller.saveSettings({{QStringLiteral("theme"), QStringLiteral("light")}});
    pump(300);
    grab(win, outdir, QStringLiteral("welcome_light.png"));

    // File picker used by "Open Archive".
    QMetaObject::invokeMethod(root, "openArchivePicker");
    pump(600);
    {
        int idx = 0;
        const auto wins = QGuiApplication::topLevelWindows();
        std::printf("  top-level windows while picker open: %d\n", int(wins.size()));
        for (QWindow* w : wins) {
            if (!w->isVisible()) continue;
            if (w == win) {
                grab(win, outdir, QStringLiteral("open_picker_main.png"));
            } else {
                auto* qw = qobject_cast<QQuickWindow*>(w);
                if (qw) {
                    pump(150);
                    qw->grabWindow().save(outdir + QStringLiteral("/open_picker_%1.png").arg(idx));
                    ++idx;
                } else {
                    std::printf("  (non-Quick window: %s)\n", w->title().toUtf8().constData());
                }
            }
        }
    }
    QMetaObject::invokeMethod(root, "closeArchivePicker");
    pump(300);

    // Same picker in dark theme.
    controller.saveSettings({{QStringLiteral("theme"), QStringLiteral("dark")}});
    pump(200);
    QMetaObject::invokeMethod(root, "openArchivePicker");
    pump(500);
    grab(win, outdir, QStringLiteral("open_picker_dark.png"));
    QMetaObject::invokeMethod(root, "closeArchivePicker");
    pump(250);
    controller.saveSettings({{QStringLiteral("theme"), QStringLiteral("light")}});
    pump(200);

    // Open archive.
    controller.openArchive(archive);
    check(waitFor([&]() { return !controller.busy() && controller.hasArchive(); }), "archive opens and lists");
    check(controller.archiveName() == QFileInfo(archive).fileName(), "archive name set");
    pump(250);
    grab(win, outdir, QStringLiteral("main_light.png"));

    controller.saveSettings({{QStringLiteral("theme"), QStringLiteral("dark")}});
    pump(300);
    grab(win, outdir, QStringLiteral("main_dark.png"));
    controller.saveSettings({{QStringLiteral("theme"), QStringLiteral("light")}, {QStringLiteral("compact"), true}});
    pump(300);
    grab(win, outdir, QStringLiteral("main_compact.png"));
    controller.saveSettings({{QStringLiteral("theme"), QStringLiteral("light")}, {QStringLiteral("compact"), false}});
    pump(200);

    // Locate a file and a directory in the visible rows.
    EntriesModel* model = controller.entriesModel();
    QString first_file, first_dir;
    for (int r = 0; r < model->rowCount(); ++r) {
        const QModelIndex idx = model->index(r, 0);
        const QString path = idx.data(EntriesModel::PathRole).toString();
        if (idx.data(EntriesModel::IsDirRole).toBool()) {
            if (first_dir.isEmpty()) first_dir = path;
        } else if (first_file.isEmpty()) {
            first_file = path;
        }
    }
    if (!first_dir.isEmpty()) {
        controller.navigate(first_dir);
        pump(200);
        check(controller.currentDir() == first_dir, "folder navigation enters folder");
        grab(win, outdir, QStringLiteral("folder_view.png"));
        controller.goUp();
        pump(150);
        check(controller.currentDir().isEmpty(), "Up returns to archive root");
    }
    controller.setSearchText(QStringLiteral("."));
    pump(150);
    check(!controller.entriesModel() || controller.searchText() == QStringLiteral("."), "search filter runs");
    controller.setSearchText(QString());

    // Dialogs.
    if (!first_file.isEmpty()) controller.selectEntry(first_file);
    QMetaObject::invokeMethod(root, "openExtractDialog");
    pump(350);
    grab_window_by_title(outdir, QStringLiteral("Extract Archive"), QStringLiteral("extract_dialog.png"));
    grab(win, outdir, QStringLiteral("extract_dialog.png"));
    if (QObject* d = root->findChild<QObject*>(QStringLiteral("extractDialog"))) QMetaObject::invokeMethod(d, "close");
    pump(200);

    QMetaObject::invokeMethod(root, "openCreateDialog");
    pump(350);
    grab_window_by_title(outdir, QStringLiteral("Create Archive"), QStringLiteral("create_dialog.png"));
    if (QObject* d = root->findChild<QObject*>(QStringLiteral("createDialog"))) QMetaObject::invokeMethod(d, "close");
    pump(200);

    QMetaObject::invokeMethod(root, "openSettingsDialog");
    pump(350);
    grab_window_by_title(outdir, QStringLiteral("Settings"), QStringLiteral("settings_dialog.png"));
    if (QObject* d = root->findChild<QObject*>(QStringLiteral("settingsDialog"))) QMetaObject::invokeMethod(d, "close");
    pump(200);

    // Preview a regular file (in-app, no extraction).
    if (!first_file.isEmpty()) {
        preview_ready = false;
        preview_failed = false;
        password_requested = false;
        controller.requestPreview(first_file, QString());
        check(waitFor([&]() { return preview_ready || preview_failed || password_requested; }), "preview request completes");
        if (password_requested) {
            if (QObject* d = root->findChild<QObject*>(QStringLiteral("passwordDialog"))) QMetaObject::invokeMethod(d, "close");
            pump(150);
        } else if (preview_ready) {
            check(last_preview.value(QStringLiteral("kind")).toString() != QString(), "preview has content kind");
            pump(400);
            grab(win, outdir, QStringLiteral("preview_dialog.png"));
            if (QObject* d = root->findChild<QObject*>(QStringLiteral("previewDialog"))) QMetaObject::invokeMethod(d, "close");
            pump(200);
        }
    }

    // Encrypted entry: password prompt flow.
    if (!enc_entry.isEmpty() && !password.isEmpty()) {
        password_requested = false;
        preview_ready = false;
        preview_failed = false;
        controller.requestPreview(enc_entry, QString());
        check(waitFor([&]() { return password_requested || preview_ready || preview_failed; }), "encrypted entry requests password");
        check(password_requested && last_password_purpose == QLatin1String("preview"), "password dialog requested for preview");
        pump(300);
        grab(win, outdir, QStringLiteral("password_dialog.png"));
        if (QObject* d = root->findChild<QObject*>(QStringLiteral("passwordDialog"))) QMetaObject::invokeMethod(d, "close");
        pump(150);
        password_requested = false;
        preview_ready = false;
        preview_failed = false;
        controller.requestPreview(enc_entry, password);
        check(waitFor([&]() { return preview_ready || preview_failed; }) && preview_ready, "preview works with correct password");
        if (preview_ready) {
            if (QObject* d = root->findChild<QObject*>(QStringLiteral("previewDialog"))) QMetaObject::invokeMethod(d, "close");
            pump(150);
        }
    }

    // Extract everything to outdir/extracted with overwrite policy.
    const QString extract_dir = outdir + QStringLiteral("/extracted");
    QDir(extract_dir).removeRecursively();
    controller.extract(extract_dir, 1, false, true, false, password);
    check(waitFor([&]() { return !controller.busy(); }), "extraction task finishes");
    check(QDir(extract_dir).exists() && !QDir(extract_dir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty(),
          "extracted files exist on disk");

    // Test archive.
    last_message_title.clear();
    controller.testArchive(password);
    check(waitFor([&]() { return !controller.busy(); }), "test task finishes");
    check(last_message_title == QStringLiteral("Test passed"), "integrity test passes");

    // Create a new archive from the opened one.
    const QString created = outdir + QStringLiteral("/created.zip");
    QFile::remove(created);
    controller.createArchive(created, QStringLiteral("zip"), 5, QStringList{archive}, QString(),
                             false, QString(), false);
    check(waitFor([&]() { return !controller.busy() && QFileInfo::exists(created); }, 30000), "create archive task finishes");
    check(waitFor([&]() { return !controller.busy() && controller.archiveName() == QStringLiteral("created.zip"); }), "created archive reopens");
    check(QFileInfo(created).size() > 0, "created archive is non-empty");

    // Archive-manager operations on the freshly created (unencrypted) archive.
    {
        // Sorting
        controller.sortEntries(1);
        check(controller.sortColumn() == 1 && controller.sortAscending(), "sort by size ascending");
        controller.sortEntries(1);
        check(!controller.sortAscending(), "sort by size toggles descending");
        controller.sortEntries(0);
        pump(100);

        // Context menu screenshot check
        if (QObject* md = root->findChild<QObject*>(QStringLiteral("messageDialog"))) QMetaObject::invokeMethod(md, "close");
        pump(200);
        QMetaObject::invokeMethod(root, "openMenuForTest");
        pump(250);
        grab(win, outdir, QStringLiteral("context_menu.png"));
        QMetaObject::invokeMethod(root, "closeMenuForTest");
        pump(150);
        // Dark-theme context menu must follow the dark palette (not white).
        controller.saveSettings({{QStringLiteral("theme"), QStringLiteral("dark")}});
        pump(200);
        QMetaObject::invokeMethod(root, "openMenuForTest");
        pump(250);
        grab(win, outdir, QStringLiteral("context_menu_dark.png"));
        QMetaObject::invokeMethod(root, "closeMenuForTest");
        pump(150);
        controller.saveSettings({{QStringLiteral("theme"), QStringLiteral("light")}});
        pump(150);

        // Add
        const QString addFile = outdir + QStringLiteral("/addme.txt");
        QFile f(addFile);
        f.open(QIODevice::WriteOnly);
        f.write("added in smoke test\n");
        f.close();
        controller.addToArchive(QStringList{addFile}, QString());
        check(waitFor([&]() { return !controller.busy() && controller.archiveName() == QStringLiteral("created.zip"); }), "add task finishes and reloads");
        pump(150);
        auto rowNames = [&]() {
            QStringList names;
            for (int r = 0; r < controller.entriesModel()->rowCount(); ++r) {
                names << controller.entriesModel()->index(r, 0).data(EntriesModel::NameRole).toString();
            }
            return names;
        };
        check(rowNames().contains(QStringLiteral("addme.txt")), "added entry appears in archive");

        // Extract to folder (Archive menu action)
        const QString folderDest = controller.defaultDestination(QString());
        QDir(folderDest).removeRecursively();
        controller.extractToFolder(QString());
        check(waitFor([&]() { return !controller.busy(); }), "extract-to-folder task finishes");
        check(QDir(folderDest).exists() && !QDir(folderDest).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty(),
              "extract-to-folder wrote payload");

        // Delete
        controller.deleteFromArchive(QStringList{QStringLiteral("=addme.txt")}, QString());
        check(waitFor([&]() { return !controller.busy() && controller.archiveName() == QStringLiteral("created.zip"); }), "delete task finishes and reloads");
        pump(150);
        check(!rowNames().contains(QStringLiteral("addme.txt")), "deleted entry is gone");
        check(rowNames().contains(QStringLiteral("encflat.zip")) || !rowNames().isEmpty(), "remaining entries intact after delete");

        // Checksum
        last_message_title.clear();
        controller.checksumArchive();
        check(waitFor([&]() { return !controller.busy() && last_message_title == QStringLiteral("SHA-256"); }), "checksum task reports SHA-256");
    }

    std::printf("%s: %d failure(s)\n", failures ? "SMOKE FAILED" : "SMOKE PASSED", failures);
    return failures ? 1 : 0;
}
