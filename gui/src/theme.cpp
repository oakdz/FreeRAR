// FreeRAR GUI — classic modern appearance state (implementation)
// SPDX-License-Identifier: GPL-3.0-or-later

#include "theme.h"

Theme::Theme(QObject* parent) : QObject(parent) {}

void Theme::setAppearance(bool dark, bool compact) {
    if (dark_ == dark && compact_ == compact) return;
    dark_ = dark;
    compact_ = compact;
    emit changed();
}
