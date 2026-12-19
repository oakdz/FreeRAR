// FreeRAR GUI — shared dialog helpers and the Create / Extract dialogs
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>

#include "../core/freerar.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QSlider;

QString extension_for_format(freerar::Format f);
// Removes a trailing known archive extension (".zip", ".tar.gz", ".7z", ...).
QString strip_archive_extension(const QString& path);
// True if the name ends in a known archive extension.
bool has_archive_extension(const QString& path);

// ---- Create archive dialog -------------------------------------------------

class CreateDialog : public QDialog {
    Q_OBJECT
public:
    explicit CreateDialog(QWidget* parent = nullptr);

    void setInputs(const QStringList& paths);
    QString archivePath() const;
    QStringList inputs() const;
    freerar::CreateOptions options() const;

public slots:
    void accept() override;

private slots:
    void browseArchive();
    void addFiles();
    void addFolder();
    void removeSelected();
    void clearItems();
    void onFormatChanged(int index);
    void onLevelChanged(int value);

private:
    void addInputs(const QStringList& paths);
    void refreshList();

    QLineEdit* path_edit_ = nullptr;
    QComboBox* format_combo_ = nullptr;
    QSlider* level_slider_ = nullptr;
    QLabel* level_label_ = nullptr;
    QListWidget* items_ = nullptr;
    QLabel* count_label_ = nullptr;
    QLineEdit* exclude_edit_ = nullptr;
    QCheckBox* follow_check_ = nullptr;
    QStringList inputs_;
};

// ---- Extract dialog --------------------------------------------------------

class ExtractDialog : public QDialog {
    Q_OBJECT
public:
    ExtractDialog(const QString& archivePath, int selectedCount, bool hasSelection,
                  QWidget* parent = nullptr);

    QString destination() const;
    freerar::OverwritePolicy overwritePolicy() const;
    bool selectedOnly() const;
    bool preserveAttributes() const;
    bool noSymlinks() const;

private slots:
    void browseDestination();

private:
    QLineEdit* dest_edit_ = nullptr;
    QComboBox* overwrite_combo_ = nullptr;
    QCheckBox* selected_check_ = nullptr;
    QCheckBox* attrs_check_ = nullptr;
    QCheckBox* no_symlink_check_ = nullptr;
};
