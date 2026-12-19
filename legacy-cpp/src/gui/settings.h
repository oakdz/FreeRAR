// FreeRAR GUI — persistent application settings
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QStringList>

#include "../core/freerar.h"

enum class ThemeMode { System = 0, Light = 1, Dark = 2 };

struct AppAppearance {
    ThemeMode theme = ThemeMode::System;
    bool liquid_glass = false; // translucent "Liquid Glass" panels over a gradient
    bool compact = false;      // denser spacing
};

struct AppSettings {
    AppAppearance appearance;
    freerar::OverwritePolicy extract_overwrite = freerar::OverwritePolicy::Ask;
    bool preserve_attrs = true;
    bool no_symlinks = false;
    int max_entries = 0;    // 0 = unlimited
    int max_total_mb = 0;   // 0 = unlimited
    int max_file_mb = 0;    // 0 = unlimited
    bool show_sidebar = true;
    QStringList recent;
};

AppSettings load_settings();
void save_settings(const AppSettings& settings);
void add_recent_archive(AppSettings& settings, const QString& path);
