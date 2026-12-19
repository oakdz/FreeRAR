// FreeRAR GUI — palettes, stylesheet and Liquid Glass appearance
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QColor>
#include <QString>

#include "settings.h"

class QApplication;

bool effective_dark(const AppSettings& settings);
QColor accent_color(bool dark);
void apply_appearance(QApplication& app, const AppSettings& settings);
