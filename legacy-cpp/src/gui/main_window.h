// FreeRAR GUI — main window
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QMainWindow>

#include "worker.h"

class QAction;
class QLabel;
class QProgressBar;
class QPushButton;
class QSortFilterProxyModel;
class QTableView;
class ArchiveModel;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);

    bool openArchive(const QString& path);
    freerar::OverwritePolicy promptOverwrite(const QString& path, quint64 size);

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private slots:
    void newArchive();
    void addToNewArchive();
    void openArchiveDialog();
    void closeArchive();
    void extractWithDialog();
    void testArchive();
    void showAbout();
    void onProgress(quint64 done, quint64 total, int index, int count, const QString& current);
    void onWorkerFinished();
    void onCancel();
    void onActivated(const QModelIndex& index);

private:
    void startWorker(Worker* worker, const QString& action_label);
    void setBusy(bool busy);
    void updateActions();
    void showCreateDialog(const QStringList& prefill);
    QStringList selectedPatterns() const;

    QString current_archive_;
    ArchiveModel* model_ = nullptr;
    QSortFilterProxyModel* proxy_ = nullptr;
    QTableView* view_ = nullptr;
    QLabel* summary_label_ = nullptr;
    QLabel* busy_label_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QPushButton* cancel_btn_ = nullptr;

    QAction* act_new_ = nullptr;
    QAction* act_add_ = nullptr;
    QAction* act_open_ = nullptr;
    QAction* act_close_ = nullptr;
    QAction* act_extract_ = nullptr;
    QAction* act_test_ = nullptr;
    QAction* act_about_ = nullptr;
    QAction* act_quit_ = nullptr;

    Worker* worker_ = nullptr;
    Worker::Kind pending_kind_ = Worker::Kind::List;
    QString busy_action_;
    QString pending_dest_;
    bool busy_ = false;
    bool overwrite_all_ = false;
};
