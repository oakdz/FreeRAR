// FreeRAR GUI — persistent application settings (implementation)
// SPDX-License-Identifier: GPL-3.0-or-later

#include "settings.h"

#include <QFileInfo>
#include <QSettings>

AppSettings load_settings() {
    QSettings s;
    AppSettings a;
    int theme = s.value(QStringLiteral("appearance/theme"), 0).toInt();
    a.appearance.theme = static_cast<ThemeMode>(theme < 0 || theme > 2 ? 0 : theme);
    a.appearance.liquid_glass = s.value(QStringLiteral("appearance/liquid_glass"), false).toBool();
    a.appearance.compact = s.value(QStringLiteral("appearance/compact"), false).toBool();

    int ow = s.value(QStringLiteral("extract/overwrite"), static_cast<int>(freerar::OverwritePolicy::Ask)).toInt();
    if (ow < 0 || ow > 3) ow = static_cast<int>(freerar::OverwritePolicy::Ask);
    a.extract_overwrite = static_cast<freerar::OverwritePolicy>(ow);
    a.preserve_attrs = s.value(QStringLiteral("extract/preserve"), true).toBool();
    a.no_symlinks = s.value(QStringLiteral("extract/no_symlinks"), false).toBool();

    a.max_entries = s.value(QStringLiteral("security/max_entries"), 0).toInt();
    a.max_total_mb = s.value(QStringLiteral("security/max_total_mb"), 0).toInt();
    a.max_file_mb = s.value(QStringLiteral("security/max_file_mb"), 0).toInt();
    if (a.max_entries < 0) a.max_entries = 0;
    if (a.max_total_mb < 0) a.max_total_mb = 0;
    if (a.max_file_mb < 0) a.max_file_mb = 0;

    a.show_sidebar = s.value(QStringLiteral("view/show_sidebar"), true).toBool();
    a.recent = s.value(QStringLiteral("recent/archives")).toStringList();
    return a;
}

void save_settings(const AppSettings& settings) {
    QSettings s;
    s.setValue(QStringLiteral("appearance/theme"), static_cast<int>(settings.appearance.theme));
    s.setValue(QStringLiteral("appearance/liquid_glass"), settings.appearance.liquid_glass);
    s.setValue(QStringLiteral("appearance/compact"), settings.appearance.compact);
    s.setValue(QStringLiteral("extract/overwrite"), static_cast<int>(settings.extract_overwrite));
    s.setValue(QStringLiteral("extract/preserve"), settings.preserve_attrs);
    s.setValue(QStringLiteral("extract/no_symlinks"), settings.no_symlinks);
    s.setValue(QStringLiteral("security/max_entries"), settings.max_entries);
    s.setValue(QStringLiteral("security/max_total_mb"), settings.max_total_mb);
    s.setValue(QStringLiteral("security/max_file_mb"), settings.max_file_mb);
    s.setValue(QStringLiteral("view/show_sidebar"), settings.show_sidebar);
    s.setValue(QStringLiteral("recent/archives"), settings.recent);
    s.sync();
}

void add_recent_archive(AppSettings& settings, const QString& path) {
    QString abs = QFileInfo(path).absoluteFilePath();
    settings.recent.removeAll(abs);
    settings.recent.prepend(abs);
    while (settings.recent.size() > 12) settings.recent.removeLast();
    save_settings(settings);
}
