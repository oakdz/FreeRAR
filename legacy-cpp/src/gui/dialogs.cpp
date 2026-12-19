// FreeRAR GUI — Create / Extract dialogs (implementation)
// SPDX-License-Identifier: GPL-3.0-or-later

#include "dialogs.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSlider>
#include <QVBoxLayout>

#include <algorithm>

QString extension_for_format(freerar::Format f) {
    switch (f) {
        case freerar::Format::SevenZip: return QStringLiteral(".7z");
        case freerar::Format::Zip: return QStringLiteral(".zip");
        case freerar::Format::Tar: return QStringLiteral(".tar");
        case freerar::Format::TarGz: return QStringLiteral(".tar.gz");
        case freerar::Format::TarXz: return QStringLiteral(".tar.xz");
        case freerar::Format::TarBz2: return QStringLiteral(".tar.bz2");
        case freerar::Format::TarZst: return QStringLiteral(".tar.zst");
    }
    return QStringLiteral(".7z");
}

static const char* const kKnownSuffixes[] = {
    ".tar.gz", ".tar.xz", ".tar.bz2", ".tar.zst",
    ".tgz", ".txz", ".tbz2", ".tbz", ".tzst",
    ".tar", ".zip", ".7z",
};

QString strip_archive_extension(const QString& path) {
    QString lower = path.toLower();
    for (const char* suf : kKnownSuffixes) {
        QString s = QString::fromLatin1(suf);
        if (lower.size() > s.size() && lower.endsWith(s)) {
            return path.left(path.size() - s.size());
        }
    }
    return path;
}

bool has_archive_extension(const QString& path) {
    freerar::Format f;
    return freerar::format_from_extension(path.toStdString(), f);
}

// ============================================================================
// CreateDialog
// ============================================================================

CreateDialog::CreateDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Create Archive"));
    setMinimumWidth(620);

    path_edit_ = new QLineEdit(this);
    path_edit_->setPlaceholderText(QStringLiteral("Choose where to save the new archive…"));
    auto* browse_btn = new QPushButton(QStringLiteral("Browse…"), this);

    format_combo_ = new QComboBox(this);
    for (freerar::Format f : freerar::all_formats()) {
        format_combo_->addItem(QString::fromUtf8(freerar::format_description(f)), static_cast<int>(f));
    }
    format_combo_->setCurrentIndex(0); // 7z

    level_slider_ = new QSlider(Qt::Horizontal, this);
    level_slider_->setRange(0, 9);
    level_slider_->setValue(5);
    level_slider_->setTickPosition(QSlider::TicksBelow);
    level_slider_->setTickInterval(1);
    level_label_ = new QLabel(this);
    level_label_->setMinimumWidth(90);

    exclude_edit_ = new QLineEdit(this);
    exclude_edit_->setPlaceholderText(QStringLiteral("Patterns to skip, separated by commas (e.g. *.tmp, .git, node_modules)"));

    follow_check_ = new QCheckBox(QStringLiteral("Follow symlinks (archive the files they point to)"), this);

    auto* path_row = new QHBoxLayout();
    path_row->addWidget(path_edit_, 1);
    path_row->addWidget(browse_btn);

    auto* level_row = new QHBoxLayout();
    level_row->addWidget(level_slider_, 1);
    level_row->addWidget(level_label_);

    auto* form = new QFormLayout();
    form->addRow(QStringLiteral("Archive file:"), path_row);
    form->addRow(QStringLiteral("Format:"), format_combo_);
    form->addRow(QStringLiteral("Compression:"), level_row);
    form->addRow(QStringLiteral("Exclude:"), exclude_edit_);
    form->addRow(QString(), follow_check_);

    count_label_ = new QLabel(this);
    items_ = new QListWidget(this);
    items_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    items_->setAlternatingRowColors(true);
    items_->setMinimumHeight(170);

    auto* add_files_btn = new QPushButton(QStringLiteral("Add Files…"), this);
    auto* add_folder_btn = new QPushButton(QStringLiteral("Add Folder…"), this);
    auto* remove_btn = new QPushButton(QStringLiteral("Remove"), this);
    auto* clear_btn = new QPushButton(QStringLiteral("Clear"), this);
    auto* items_buttons = new QHBoxLayout();
    items_buttons->addWidget(add_files_btn);
    items_buttons->addWidget(add_folder_btn);
    items_buttons->addStretch(1);
    items_buttons->addWidget(remove_btn);
    items_buttons->addWidget(clear_btn);

    auto* buttons = new QDialogButtonBox(this);
    auto* ok_btn = buttons->addButton(QStringLiteral("Create Archive"), QDialogButtonBox::AcceptRole);
    ok_btn->setDefault(true);
    buttons->addButton(QDialogButtonBox::Cancel);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addSpacing(8);
    layout->addWidget(count_label_);
    layout->addWidget(items_, 1);
    layout->addLayout(items_buttons);
    layout->addSpacing(8);
    layout->addWidget(buttons);

    connect(browse_btn, &QPushButton::clicked, this, &CreateDialog::browseArchive);
    connect(add_files_btn, &QPushButton::clicked, this, &CreateDialog::addFiles);
    connect(add_folder_btn, &QPushButton::clicked, this, &CreateDialog::addFolder);
    connect(remove_btn, &QPushButton::clicked, this, &CreateDialog::removeSelected);
    connect(clear_btn, &QPushButton::clicked, this, &CreateDialog::clearItems);
    connect(format_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &CreateDialog::onFormatChanged);
    connect(level_slider_, &QSlider::valueChanged, this, &CreateDialog::onLevelChanged);
    connect(buttons, &QDialogButtonBox::accepted, this, &CreateDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(items_, &QListWidget::itemSelectionChanged, this, [this]() {
        // Nothing needed; Remove reads the selection when clicked.
    });

    onLevelChanged(level_slider_->value());
    onFormatChanged(format_combo_->currentIndex());
}

void CreateDialog::setInputs(const QStringList& paths) {
    addInputs(paths);
    if (path_edit_->text().isEmpty() && !inputs_.isEmpty()) {
        QFileInfo fi(inputs_.first());
        QString base = fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
        QString name = fi.isDir() ? fi.fileName() : fi.completeBaseName();
        if (name.isEmpty()) name = QStringLiteral("archive");
        freerar::Format f = options().format;
        path_edit_->setText(QDir(base).filePath(name + extension_for_format(f)));
    }
}

QString CreateDialog::archivePath() const {
    return path_edit_->text().trimmed();
}

QStringList CreateDialog::inputs() const {
    return inputs_;
}

freerar::CreateOptions CreateDialog::options() const {
    freerar::CreateOptions o;
    o.format = static_cast<freerar::Format>(format_combo_->currentData().toInt());
    o.level = level_slider_->value();
    o.follow_symlinks = follow_check_->isChecked();
    const QString ex = exclude_edit_->text();
    for (const QString& part : ex.split(QRegularExpression(QStringLiteral("[,;]")), Qt::SkipEmptyParts)) {
        QString p = part.trimmed();
        if (!p.isEmpty()) o.excludes.push_back(p.toStdString());
    }
    return o;
}

void CreateDialog::browseArchive() {
    freerar::Format f = options().format;
    QString ext = extension_for_format(f);
    QString filter = QStringLiteral("%1 archive (*%1);;All files (*)").arg(ext);
    QString start = path_edit_->text();
    if (start.isEmpty() && !inputs_.isEmpty()) {
        QFileInfo fi(inputs_.first());
        QString name = fi.isDir() ? fi.fileName() : fi.completeBaseName();
        if (name.isEmpty()) name = QStringLiteral("archive");
        start = QDir(fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath()).filePath(name + ext);
    }
    QString chosen = QFileDialog::getSaveFileName(this, QStringLiteral("Save Archive As"), start, filter);
    if (chosen.isEmpty()) return;
    format_combo_->blockSignals(true);
    freerar::Format guessed;
    if (freerar::format_from_extension(chosen.toStdString(), guessed)) {
        int idx = format_combo_->findData(static_cast<int>(guessed));
        if (idx >= 0) format_combo_->setCurrentIndex(idx);
    } else if (QFileInfo(chosen).suffix().isEmpty()) {
        chosen += ext;
    }
    format_combo_->blockSignals(false);
    onFormatChanged(format_combo_->currentIndex());
    path_edit_->setText(chosen);
}

void CreateDialog::addInputs(const QStringList& paths) {
    for (const QString& raw : paths) {
        if (raw.isEmpty()) continue;
        QString clean = QDir::cleanPath(raw);
        if (!inputs_.contains(clean)) inputs_.push_back(clean);
    }
    refreshList();
}

void CreateDialog::refreshList() {
    items_->clear();
    for (const QString& p : inputs_) items_->addItem(p);
    count_label_->setText(QStringLiteral("Items to archive (%1):").arg(inputs_.size()));
}

void CreateDialog::addFiles() {
    QString start = inputs_.isEmpty() ? QDir::homePath() : QFileInfo(inputs_.first()).absolutePath();
    QStringList files = QFileDialog::getOpenFileNames(this, QStringLiteral("Add Files"), start);
    if (!files.isEmpty()) addInputs(files);
}

void CreateDialog::addFolder() {
    QString start = inputs_.isEmpty() ? QDir::homePath() : QFileInfo(inputs_.first()).absolutePath();
    QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Add Folder"), start);
    if (!dir.isEmpty()) addInputs(QStringList{dir});
}

void CreateDialog::removeSelected() {
    QList<QListWidgetItem*> sel = items_->selectedItems();
    for (QListWidgetItem* it : sel) {
        int row = items_->row(it);
        if (row >= 0 && row < inputs_.size()) inputs_.removeAt(row);
    }
    refreshList();
}

void CreateDialog::clearItems() {
    inputs_.clear();
    refreshList();
}

void CreateDialog::onFormatChanged(int index) {
    if (index < 0) return;
    freerar::Format f = static_cast<freerar::Format>(format_combo_->itemData(index).toInt());
    const bool compressible = (f != freerar::Format::Tar);
    level_slider_->setEnabled(compressible);
    level_label_->setEnabled(compressible);

    QString path = path_edit_->text();
    if (!path.isEmpty() && has_archive_extension(path)) {
        QString base = strip_archive_extension(path);
        path_edit_->setText(base + extension_for_format(f));
    }
    onLevelChanged(level_slider_->value());
}

void CreateDialog::onLevelChanged(int value) {
    freerar::Format f = static_cast<freerar::Format>(format_combo_->currentData().toInt());
    if (f == freerar::Format::Tar) {
        level_label_->setText(QStringLiteral("none (tar)"));
        return;
    }
    const char* word = "Normal";
    if (value == 0) word = "Store only";
    else if (value == 1) word = "Fastest";
    else if (value <= 3) word = "Fast";
    else if (value <= 5) word = "Normal";
    else if (value <= 7) word = "Better";
    else word = "Maximum";
    level_label_->setText(QStringLiteral("%1 — %2").arg(value).arg(QString::fromLatin1(word)));
}

void CreateDialog::accept() {
    QString path = path_edit_->text().trimmed();
    if (path.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Create Archive"),
                             QStringLiteral("Choose a file name for the new archive."));
        return;
    }
    if (inputs_.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Create Archive"),
                             QStringLiteral("Add at least one file or folder to archive."));
        return;
    }
    freerar::Format f = options().format;
    if (QFileInfo(path).suffix().isEmpty()) {
        path += extension_for_format(f);
        path_edit_->setText(path);
    }
    QFileInfo fi(path);
    if (fi.exists()) {
        auto btn = QMessageBox::question(
            this, QStringLiteral("Replace Archive"),
            QStringLiteral("\"%1\" already exists.\n\nReplace it with the new archive?").arg(fi.fileName()),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (btn != QMessageBox::Yes) return;
    }
    QDir().mkpath(fi.absolutePath());
    QDialog::accept();
}

// ============================================================================
// ExtractDialog
// ============================================================================

ExtractDialog::ExtractDialog(const QString& archivePath, int selectedCount, bool hasSelection,
                             QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(QStringLiteral("Extract Archive"));
    setMinimumWidth(560);

    QString stripped = has_archive_extension(archivePath) ? strip_archive_extension(archivePath)
                                                           : archivePath + QStringLiteral("_extracted");
    QFileInfo fi(stripped);
    QString default_dest = QDir(fi.absolutePath()).filePath(fi.fileName());

    dest_edit_ = new QLineEdit(default_dest, this);
    auto* browse_btn = new QPushButton(QStringLiteral("Browse…"), this);
    auto* dest_row = new QHBoxLayout();
    dest_row->addWidget(dest_edit_, 1);
    dest_row->addWidget(browse_btn);

    overwrite_combo_ = new QComboBox(this);
    overwrite_combo_->addItem(QStringLiteral("Ask me for each file"), static_cast<int>(freerar::OverwritePolicy::Ask));
    overwrite_combo_->addItem(QStringLiteral("Overwrite existing files"), static_cast<int>(freerar::OverwritePolicy::Overwrite));
    overwrite_combo_->addItem(QStringLiteral("Skip existing files"), static_cast<int>(freerar::OverwritePolicy::Skip));
    overwrite_combo_->addItem(QStringLiteral("Rename extracted files (name (1).ext)"), static_cast<int>(freerar::OverwritePolicy::Rename));

    selected_check_ = new QCheckBox(QStringLiteral("Extract only the selected items (%1)").arg(selectedCount), this);
    selected_check_->setChecked(hasSelection);
    selected_check_->setEnabled(hasSelection);

    attrs_check_ = new QCheckBox(QStringLiteral("Preserve permissions and modification times"), this);
    attrs_check_->setChecked(true);

    no_symlink_check_ = new QCheckBox(QStringLiteral("Do not create symlinks"), this);
    no_symlink_check_->setChecked(false);

    auto* form = new QFormLayout();
    form->addRow(QStringLiteral("Destination folder:"), dest_row);
    form->addRow(QStringLiteral("If a file already exists:"), overwrite_combo_);

    auto* buttons = new QDialogButtonBox(this);
    auto* ok_btn = buttons->addButton(QStringLiteral("Extract"), QDialogButtonBox::AcceptRole);
    ok_btn->setDefault(true);
    buttons->addButton(QDialogButtonBox::Cancel);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(selected_check_);
    layout->addWidget(attrs_check_);
    layout->addWidget(no_symlink_check_);
    layout->addSpacing(8);
    layout->addWidget(buttons);

    connect(browse_btn, &QPushButton::clicked, this, &ExtractDialog::browseDestination);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

void ExtractDialog::browseDestination() {
    QString start = dest_edit_->text();
    QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Choose Destination Folder"), start);
    if (!dir.isEmpty()) dest_edit_->setText(dir);
}

QString ExtractDialog::destination() const {
    return dest_edit_->text().trimmed();
}

freerar::OverwritePolicy ExtractDialog::overwritePolicy() const {
    return static_cast<freerar::OverwritePolicy>(overwrite_combo_->currentData().toInt());
}

bool ExtractDialog::selectedOnly() const {
    return selected_check_->isEnabled() && selected_check_->isChecked();
}

bool ExtractDialog::preserveAttributes() const {
    return attrs_check_->isChecked();
}

bool ExtractDialog::noSymlinks() const {
    return no_symlink_check_->isChecked();
}
