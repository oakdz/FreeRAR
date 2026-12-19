// FreeRAR GUI — main window (implementation)
// SPDX-License-Identifier: GPL-3.0-or-later

#include "main_window.h"

#include "archive_model.h"
#include "dialogs.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QPushButton>
#include <QSortFilterProxyModel>
#include <QStatusBar>
#include <QStyle>
#include <QTableView>
#include <QToolBar>
#include <QUrl>

#include <algorithm>

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle(QStringLiteral("FreeRAR"));
    resize(980, 620);
    setMinimumSize(720, 440);
    setAcceptDrops(true);

    // --- actions ---
    act_new_ = new QAction(style()->standardIcon(QStyle::SP_FileDialogNewFolder),
                           QStringLiteral("New Archive…"), this);
    act_new_->setShortcut(QKeySequence::New);
    act_new_->setToolTip(QStringLiteral("Create a new archive (Ctrl+N)"));

    act_open_ = new QAction(style()->standardIcon(QStyle::SP_DirOpenIcon),
                            QStringLiteral("Open Archive…"), this);
    act_open_->setShortcut(QKeySequence::Open);
    act_open_->setToolTip(QStringLiteral("Open an existing archive (Ctrl+O)"));

    act_add_ = new QAction(style()->standardIcon(QStyle::SP_FileIcon),
                           QStringLiteral("Create from Files…"), this);
    act_add_->setToolTip(QStringLiteral("Pick files and pack them into a new archive"));

    act_extract_ = new QAction(style()->standardIcon(QStyle::SP_ArrowDown),
                               QStringLiteral("Extract…"), this);
    act_extract_->setShortcut(QKeySequence(QStringLiteral("Ctrl+E")));
    act_extract_->setToolTip(QStringLiteral("Extract all or selected entries (Ctrl+E)"));

    act_test_ = new QAction(style()->standardIcon(QStyle::SP_DialogApplyButton),
                            QStringLiteral("Test"), this);
    act_test_->setShortcut(QKeySequence(QStringLiteral("Ctrl+T")));
    act_test_->setToolTip(QStringLiteral("Check archive integrity (Ctrl+T)"));

    act_close_ = new QAction(style()->standardIcon(QStyle::SP_DialogCloseButton),
                             QStringLiteral("Close Archive"), this);
    act_close_->setShortcut(QKeySequence(QStringLiteral("Ctrl+W")));

    act_quit_ = new QAction(QStringLiteral("Quit"), this);
    act_quit_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Q")));

    act_about_ = new QAction(QStringLiteral("About FreeRAR"), this);

    // --- menus ---
    QMenu* file_menu = menuBar()->addMenu(QStringLiteral("&File"));
    file_menu->addAction(act_new_);
    file_menu->addAction(act_add_);
    file_menu->addAction(act_open_);
    file_menu->addSeparator();
    file_menu->addAction(act_close_);
    file_menu->addSeparator();
    file_menu->addAction(act_quit_);

    QMenu* archive_menu = menuBar()->addMenu(QStringLiteral("&Archive"));
    archive_menu->addAction(act_extract_);
    archive_menu->addAction(act_test_);

    QMenu* help_menu = menuBar()->addMenu(QStringLiteral("&Help"));
    help_menu->addAction(act_about_);

    // --- toolbar ---
    QToolBar* toolbar = addToolBar(QStringLiteral("Main"));
    toolbar->setObjectName(QStringLiteral("main_toolbar"));
    toolbar->setMovable(false);
    toolbar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toolbar->setIconSize(QSize(20, 20));
    toolbar->addAction(act_new_);
    toolbar->addAction(act_add_);
    toolbar->addAction(act_open_);
    toolbar->addSeparator();
    toolbar->addAction(act_extract_);
    toolbar->addAction(act_test_);
    toolbar->addSeparator();
    toolbar->addAction(act_close_);

    // --- central table ---
    model_ = new ArchiveModel(this);
    proxy_ = new QSortFilterProxyModel(this);
    proxy_->setSourceModel(model_);
    proxy_->setSortRole(Qt::UserRole);
    proxy_->setDynamicSortFilter(true);

    view_ = new QTableView(this);
    view_->setModel(proxy_);
    view_->setSortingEnabled(true);
    view_->sortByColumn(ArchiveModel::NameCol, Qt::AscendingOrder);
    view_->setSelectionBehavior(QAbstractItemView::SelectRows);
    view_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    view_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    view_->setAlternatingRowColors(true);
    view_->setShowGrid(false);
    view_->setIconSize(QSize(16, 16));
    view_->setWordWrap(false);
    view_->verticalHeader()->setVisible(false);
    view_->verticalHeader()->setDefaultSectionSize(24);
    view_->setContextMenuPolicy(Qt::ActionsContextMenu);
    QHeaderView* header = view_->horizontalHeader();
    header->setSectionResizeMode(ArchiveModel::NameCol, QHeaderView::Stretch);
    header->setSectionResizeMode(ArchiveModel::SizeCol, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(ArchiveModel::TypeCol, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(ArchiveModel::ModifiedCol, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(ArchiveModel::ModeCol, QHeaderView::ResizeToContents);
    header->setMinimumSectionSize(70);
    setCentralWidget(view_);

    // --- status bar ---
    summary_label_ = new QLabel(QStringLiteral("No archive open — create or open one to get started, or drop an archive here."), this);
    busy_label_ = new QLabel(this);
    progress_ = new QProgressBar(this);
    progress_->setRange(0, 1000);
    progress_->setFixedWidth(180);
    progress_->setTextVisible(true);
    cancel_btn_ = new QPushButton(QStringLiteral("Cancel"), this);
    statusBar()->addWidget(summary_label_, 1);
    statusBar()->addPermanentWidget(busy_label_);
    statusBar()->addPermanentWidget(progress_);
    statusBar()->addPermanentWidget(cancel_btn_);
    busy_label_->hide();
    progress_->hide();
    cancel_btn_->hide();

    // --- connections ---
    connect(act_new_, &QAction::triggered, this, &MainWindow::newArchive);
    connect(act_add_, &QAction::triggered, this, &MainWindow::addToNewArchive);
    connect(act_open_, &QAction::triggered, this, &MainWindow::openArchiveDialog);
    connect(act_close_, &QAction::triggered, this, &MainWindow::closeArchive);
    connect(act_extract_, &QAction::triggered, this, &MainWindow::extractWithDialog);
    connect(act_test_, &QAction::triggered, this, &MainWindow::testArchive);
    connect(act_about_, &QAction::triggered, this, &MainWindow::showAbout);
    connect(act_quit_, &QAction::triggered, this, &QWidget::close);
    connect(view_, &QTableView::doubleClicked, this, &MainWindow::onActivated);
    connect(cancel_btn_, &QPushButton::clicked, this, &MainWindow::onCancel);

    updateActions();
}

// ---- helpers ---------------------------------------------------------------

void MainWindow::updateActions() {
    const bool open = !current_archive_.isEmpty();
    act_close_->setEnabled(open && !busy_);
    act_extract_->setEnabled(open && !busy_);
    act_test_->setEnabled(open && !busy_);
    act_new_->setEnabled(!busy_);
    act_add_->setEnabled(!busy_);
    act_open_->setEnabled(!busy_);
    view_->setEnabled(!busy_ && open);
}

void MainWindow::setBusy(bool busy) {
    busy_ = busy;
    progress_->setVisible(busy);
    busy_label_->setVisible(busy);
    cancel_btn_->setVisible(busy);
    if (busy) {
        progress_->setValue(0);
    } else {
        progress_->reset();
        busy_label_->clear();
    }
    updateActions();
}

void MainWindow::startWorker(Worker* w, const QString& action_label) {
    if (busy_) {
        w->deleteLater();
        return;
    }
    worker_ = w;
    pending_kind_ = w->kind;
    busy_action_ = action_label;
    setBusy(true);
    busy_label_->setText(action_label);
    connect(w, &Worker::progress, this, &MainWindow::onProgress);
    connect(w, &QThread::finished, this, &MainWindow::onWorkerFinished);
    w->start();
}

void MainWindow::onCancel() {
    if (worker_) {
        worker_->cancel();
        busy_label_->setText(QStringLiteral("Cancelling…"));
        cancel_btn_->setEnabled(false);
    }
}

void MainWindow::onProgress(quint64 done, quint64 total, int index, int count, const QString& current) {
    int value = 0;
    if (total > 0) {
        value = static_cast<int>(std::min<quint64>(1000, done * 1000 / total));
    } else if (count > 0) {
        value = static_cast<int>(std::min(1000, index * 1000 / count));
    }
    progress_->setValue(value);
    progress_->setToolTip(current);
    if (count > 0) {
        busy_label_->setText(QStringLiteral("%1 — %2/%3").arg(busy_action_).arg(index).arg(count));
    } else {
        busy_label_->setText(busy_action_);
    }
}

// ---- archive ops -----------------------------------------------------------

bool MainWindow::openArchive(const QString& path) {
    if (busy_) return false;
    QFileInfo fi(path);
    if (!fi.exists() || !fi.isFile()) {
        QMessageBox::warning(this, QStringLiteral("Open Archive"),
                             QStringLiteral("File not found:\n%1").arg(path));
        return false;
    }
    current_archive_ = fi.absoluteFilePath();
    overwrite_all_ = false;
    model_->clear();
    auto* w = new Worker(Worker::Kind::List, this);
    w->archivePath = current_archive_;
    startWorker(w, QStringLiteral("Opening archive"));
    return true;
}

void MainWindow::openArchiveDialog() {
    if (busy_) return;
    QString start = current_archive_.isEmpty() ? QDir::homePath() : QFileInfo(current_archive_).absolutePath();
    QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Open Archive"), start,
        QStringLiteral("Archives (*.7z *.zip *.tar *.tar.gz *.tgz *.tar.xz *.txz *.tar.bz2 *.tbz2 *.tar.zst *.tzst "
                       "*.rar *.gz *.xz *.bz2 *.zst *.iso);;All files (*)"));
    if (!path.isEmpty()) openArchive(path);
}

void MainWindow::closeArchive() {
    if (busy_) return;
    current_archive_.clear();
    model_->clear();
    setWindowTitle(QStringLiteral("FreeRAR"));
    summary_label_->setText(QStringLiteral("No archive open — create or open one to get started, or drop an archive here."));
    statusBar()->clearMessage();
    updateActions();
}

void MainWindow::showCreateDialog(const QStringList& prefill) {
    if (busy_) return;
    CreateDialog dlg(this);
    if (!prefill.isEmpty()) dlg.setInputs(prefill);
    if (dlg.exec() != QDialog::Accepted) return;
    auto* w = new Worker(Worker::Kind::Create, this);
    w->archivePath = dlg.archivePath();
    w->inputs = dlg.inputs();
    w->createOptions = dlg.options();
    startWorker(w, QStringLiteral("Creating archive"));
}

void MainWindow::newArchive() {
    showCreateDialog({});
}

void MainWindow::addToNewArchive() {
    if (busy_) return;
    QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("Choose Files to Archive"), QDir::homePath(),
        QStringLiteral("All files (*)"));
    if (files.isEmpty()) return;
    showCreateDialog(files);
}

QStringList MainWindow::selectedPatterns() const {
    QStringList patterns;
    QModelIndexList rows = view_->selectionModel()->selectedRows();
    for (const QModelIndex& proxy_idx : rows) {
        QModelIndex src = proxy_->mapToSource(proxy_idx);
        const freerar::Entry* e = model_->entryAt(src.row());
        if (!e) continue;
        // '=' marks a literal path; the core also selects children of folders.
        patterns << (QStringLiteral("=") + QString::fromUtf8(e->path.c_str()));
    }
    patterns.removeDuplicates();
    return patterns;
}

void MainWindow::extractWithDialog() {
    if (busy_ || current_archive_.isEmpty()) return;
    QStringList patterns = selectedPatterns();
    ExtractDialog dlg(current_archive_, patterns.size(), !patterns.isEmpty(), this);
    if (dlg.exec() != QDialog::Accepted) return;
    QString dest = dlg.destination();
    if (dest.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Extract Archive"),
                             QStringLiteral("Choose a destination folder."));
        return;
    }

    freerar::ExtractOptions opts;
    opts.destination = QDir::cleanPath(dest).toStdString();
    opts.overwrite = dlg.overwritePolicy();
    opts.preserve_permissions = dlg.preserveAttributes();
    opts.preserve_mtime = dlg.preserveAttributes();
    opts.no_symlinks = dlg.noSymlinks();
    if (dlg.selectedOnly()) {
        for (const QString& p : patterns) opts.include_patterns.push_back(p.toStdString());
    }

    overwrite_all_ = false;
    auto* w = new Worker(Worker::Kind::Extract, this);
    w->archivePath = current_archive_;
    w->extractOptions = opts;
    w->askFn = [this](const QString& path, quint64 size) -> freerar::OverwritePolicy {
        freerar::OverwritePolicy result = freerar::OverwritePolicy::Skip;
        QMetaObject::invokeMethod(
            this, [&]() { result = promptOverwrite(path, size); }, Qt::BlockingQueuedConnection);
        return result;
    };
    pending_dest_ = QString::fromStdString(opts.destination);
    startWorker(w, QStringLiteral("Extracting"));
}

void MainWindow::testArchive() {
    if (busy_ || current_archive_.isEmpty()) return;
    auto* w = new Worker(Worker::Kind::Test, this);
    w->archivePath = current_archive_;
    startWorker(w, QStringLiteral("Testing archive"));
}

void MainWindow::onWorkerFinished() {
    Worker* w = worker_;
    if (!w) return;
    w->wait();
    worker_ = nullptr;
    const Worker::Kind kind = pending_kind_;
    const QString archive = current_archive_;
    const QString extract_dest = pending_dest_;
    cancel_btn_->setEnabled(true);

    if (kind == Worker::Kind::List) {
        freerar::ListResult lr = std::move(w->listResult);
        w->deleteLater();
        setBusy(false);
        if (!lr.ok) {
            if (lr.error == "Cancelled") {
                statusBar()->showMessage(QStringLiteral("Loading cancelled"), 3000);
                return;
            }
            QMessageBox::warning(this, QStringLiteral("Open Archive"),
                                 QStringLiteral("Could not open \"%1\":\n%2")
                                     .arg(QFileInfo(archive).fileName(), QString::fromStdString(lr.error)));
            current_archive_.clear();
            model_->clear();
            setWindowTitle(QStringLiteral("FreeRAR"));
            summary_label_->setText(QStringLiteral("No archive open — create or open one to get started, or drop an archive here."));
            updateActions();
            return;
        }
        int files = 0, dirs = 0, links = 0;
        for (const auto& e : lr.entries) {
            if (e.is_dir) ++dirs;
            else if (e.is_symlink) ++links;
            else ++files;
        }
        QStringList parts;
        parts << QStringLiteral("%1 entries").arg(lr.entries.size());
        if (files) parts << QStringLiteral("%1 files").arg(files);
        if (dirs) parts << QStringLiteral("%1 folders").arg(dirs);
        if (links) parts << QStringLiteral("%1 symlinks").arg(links);
        summary_label_->setText(QStringLiteral("%1  ·  %2 uncompressed")
                                    .arg(parts.join(QStringLiteral(", ")),
                                         QString::fromStdString(freerar::human_size(lr.total_size))));
        model_->setEntries(std::move(lr.entries));
        setWindowTitle(QStringLiteral("FreeRAR — %1").arg(QFileInfo(archive).fileName()));
        statusBar()->showMessage(QStringLiteral("Opened %1").arg(archive), 4000);
        updateActions();
        return;
    }

    const freerar::Result r = w->result;
    const QString created_path = w->archivePath;
    w->deleteLater();

    if (kind == Worker::Kind::Create) {
        setBusy(false);
        if (!r.ok) {
            if (!r.cancelled) {
                QMessageBox::warning(this, QStringLiteral("Create Archive"),
                                     QStringLiteral("Could not create the archive:\n%1")
                                         .arg(QString::fromStdString(r.error)));
            } else {
                statusBar()->showMessage(QStringLiteral("Archive creation cancelled"), 4000);
            }
            return;
        }
        statusBar()->showMessage(QStringLiteral("Created %1 (%2 entries, %3)")
                                     .arg(QFileInfo(created_path).fileName())
                                     .arg(r.entries)
                                     .arg(QString::fromStdString(freerar::human_size(r.bytes))),
                                 6000);
        openArchive(created_path);
        return;
    }

    if (kind == Worker::Kind::Extract) {
        setBusy(false);
        if (!r.ok) {
            if (r.cancelled) {
                statusBar()->showMessage(QStringLiteral("Extraction cancelled"), 4000);
            } else {
                QMessageBox::warning(this, QStringLiteral("Extract Archive"),
                                     QStringLiteral("Extraction failed:\n%1")
                                         .arg(QString::fromStdString(r.error)));
            }
            return;
        }
        QString msg = QStringLiteral("Extracted %1 entries (%2) to %3")
                          .arg(r.entries)
                          .arg(QString::fromStdString(freerar::human_size(r.bytes)), QDir::toNativeSeparators(extract_dest));
        if (r.skipped > 0) msg += QStringLiteral(" — %1 skipped").arg(r.skipped);
        statusBar()->showMessage(msg, 10000);
        summary_label_->setText(msg);
        return;
    }

    if (kind == Worker::Kind::Test) {
        setBusy(false);
        if (!r.ok) {
            if (r.cancelled) {
                statusBar()->showMessage(QStringLiteral("Test cancelled"), 4000);
            } else {
                QMessageBox::warning(this, QStringLiteral("Test Archive"),
                                     QStringLiteral("Integrity check FAILED:\n%1")
                                         .arg(QString::fromStdString(r.error)));
            }
            return;
        }
        QMessageBox::information(
            this, QStringLiteral("Test Archive"),
            QStringLiteral("Integrity check passed.\n\n%1 entries, %2 of data checked.")
                .arg(r.entries)
                .arg(QString::fromStdString(freerar::human_size(r.bytes))));
    }
}

// ---- overwrite prompt ------------------------------------------------------

freerar::OverwritePolicy MainWindow::promptOverwrite(const QString& path, quint64 size) {
    if (overwrite_all_) return freerar::OverwritePolicy::Overwrite;
    QMessageBox box(this);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(QStringLiteral("File Already Exists"));
    box.setText(QStringLiteral("\"%1\" already exists in the destination.")
                    .arg(QFileInfo(path).fileName()));
    box.setInformativeText(QStringLiteral("Existing file: %1 (%2)\nDo you want to replace it?")
                               .arg(QDir::toNativeSeparators(path),
                                    QString::fromStdString(freerar::human_size(size))));
    QAbstractButton* overwrite = box.addButton(QStringLiteral("Overwrite"), QMessageBox::AcceptRole);
    QAbstractButton* rename = box.addButton(QStringLiteral("Rename"), QMessageBox::ActionRole);
    QAbstractButton* skip = box.addButton(QStringLiteral("Skip"), QMessageBox::RejectRole);
    QAbstractButton* all = box.addButton(QStringLiteral("Overwrite All"), QMessageBox::YesRole);
    box.setDefaultButton(qobject_cast<QPushButton*>(skip));
    box.exec();
    QAbstractButton* clicked = box.clickedButton();
    if (clicked == overwrite) return freerar::OverwritePolicy::Overwrite;
    if (clicked == all) {
        overwrite_all_ = true;
        return freerar::OverwritePolicy::Overwrite;
    }
    if (clicked == rename) return freerar::OverwritePolicy::Rename;
    return freerar::OverwritePolicy::Skip;
}

// ---- preview on double-click -----------------------------------------------

void MainWindow::onActivated(const QModelIndex& index) {
    if (busy_ || !index.isValid()) return;
    QModelIndex src = proxy_->mapToSource(index);
    const freerar::Entry* e = model_->entryAt(src.row());
    if (!e || e->is_dir) return;
    if (e->is_encrypted) {
        QMessageBox::information(this, QStringLiteral("Open Entry"),
                                 QStringLiteral("This entry is encrypted. Extract it with a tool that supports "
                                                "passphrases (for example 7z or unzip) after saving it."));
        return;
    }
    QString key = QString::number(qHash(current_archive_ + QStringLiteral("|") + QString::fromUtf8(e->path.c_str())), 16);
    QString dir = QDir(QDir::tempPath()).filePath(QStringLiteral("freerar-preview-") + key);
    QDir(dir).removeRecursively();
    QDir().mkpath(dir);

    freerar::ExtractOptions o;
    o.destination = dir.toStdString();
    o.overwrite = freerar::OverwritePolicy::Overwrite;
    o.include_patterns = {std::string("=") + e->path};
    o.no_symlinks = true;
    o.preserve_permissions = false;
    o.preserve_mtime = false;
    freerar::Result r = freerar::extract(current_archive_.toStdString(), o);
    if (!r.ok) {
        QMessageBox::warning(this, QStringLiteral("Open Entry"),
                             QStringLiteral("Could not extract the entry:\n%1")
                                 .arg(QString::fromStdString(r.error)));
        return;
    }
    QString rel = QString::fromUtf8(e->path.c_str());
    // Reject anything that could escape the preview directory.
    if (QDir::isAbsolutePath(rel) || rel.contains(QStringLiteral("..")) ||
        QFileInfo(rel).fileName() == QStringLiteral("..")) {
        QMessageBox::warning(this, QStringLiteral("Open Entry"),
                             QStringLiteral("This entry has an unsafe path and was not opened."));
        return;
    }
    QString file = QDir::cleanPath(QDir(dir).filePath(rel));
    if (!file.startsWith(QDir::cleanPath(dir) + QLatin1Char('/')) || !QFileInfo::exists(file)) {
        QMessageBox::warning(this, QStringLiteral("Open Entry"),
                             QStringLiteral("The entry could not be extracted for preview."));
        return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(file));
}

void MainWindow::showAbout() {
    QMessageBox::about(
        this, QStringLiteral("About FreeRAR"),
        QStringLiteral("<h3>FreeRAR %1</h3>"
                       "<p>A friendly archive manager for Linux, BSD and Windows.</p>"
                       "<p>Create and open 7z, zip, tar, tar.gz, tar.xz, tar.bz2 and tar.zst archives; "
                       "read rar and many other formats.</p>"
                       "<p><b>Free and open source software</b> — licensed under the GNU General Public License v3.0 or later.</p>"
                       "<p>Built with libarchive and Qt. Source code, documentation and issue tracker live in the project repository.</p>")
            .arg(QString::fromLatin1(freerar::kVersion)));
}

// ---- drag & drop and close --------------------------------------------------

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls()) event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* event) {
    if (busy_) return;
    QStringList files;
    for (const QUrl& url : event->mimeData()->urls()) {
        if (url.isLocalFile()) files << url.toLocalFile();
    }
    if (files.isEmpty()) return;
    event->acceptProposedAction();
    if (files.size() == 1 && has_archive_extension(files.first())) {
        openArchive(files.first());
    } else {
        showCreateDialog(files);
    }
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (worker_) {
        worker_->cancel();
        worker_->wait(5000);
    }
    QMainWindow::closeEvent(event);
}
