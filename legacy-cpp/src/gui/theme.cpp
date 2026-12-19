// FreeRAR GUI — palettes, stylesheet and Liquid Glass appearance (implementation)
// SPDX-License-Identifier: GPL-3.0-or-later

#include "theme.h"

#include <QApplication>
#include <QPalette>
#include <QStyleFactory>

namespace {

QString rgba(const QColor& c, double alpha) {
    return QStringLiteral("rgba(%1, %2, %3, %4)")
        .arg(c.red())
        .arg(c.green())
        .arg(c.blue())
        .arg(alpha, 0, 'f', 3);
}

QPalette build_palette(bool dark) {
    QPalette p;
    if (!dark) {
        const QColor window(0xF3, 0xF5, 0xFA);
        const QColor base(0xFF, 0xFF, 0xFF);
        const QColor text(0x1B, 0x22, 0x33);
        const QColor accent(0x25, 0x63, 0xEB);
        p.setColor(QPalette::Window, window);
        p.setColor(QPalette::WindowText, text);
        p.setColor(QPalette::Base, base);
        p.setColor(QPalette::AlternateBase, QColor(0xF7, 0xF9, 0xFC));
        p.setColor(QPalette::Text, text);
        p.setColor(QPalette::Button, QColor(0xFF, 0xFF, 0xFF));
        p.setColor(QPalette::ButtonText, text);
        p.setColor(QPalette::ToolTipBase, QColor(0x1B, 0x22, 0x33));
        p.setColor(QPalette::ToolTipText, Qt::white);
        p.setColor(QPalette::Highlight, accent);
        p.setColor(QPalette::HighlightedText, Qt::white);
        p.setColor(QPalette::PlaceholderText, QColor(0x8A, 0x93, 0xA6));
        p.setColor(QPalette::Link, accent);
        p.setColor(QPalette::Disabled, QPalette::Text, QColor(0x9A, 0xA3, 0xB2));
        p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(0x9A, 0xA3, 0xB2));
        p.setColor(QPalette::Disabled, QPalette::WindowText, QColor(0x9A, 0xA3, 0xB2));
    } else {
        const QColor window(0x0F, 0x14, 0x1D);
        const QColor base(0x17, 0x1E, 0x2B);
        const QColor text(0xE6, 0xED, 0xF7);
        const QColor accent(0x4F, 0x8C, 0xFF);
        p.setColor(QPalette::Window, window);
        p.setColor(QPalette::WindowText, text);
        p.setColor(QPalette::Base, base);
        p.setColor(QPalette::AlternateBase, QColor(0x1B, 0x23, 0x31));
        p.setColor(QPalette::Text, text);
        p.setColor(QPalette::Button, QColor(0x1D, 0x26, 0x36));
        p.setColor(QPalette::ButtonText, text);
        p.setColor(QPalette::ToolTipBase, QColor(0x23, 0x2D, 0x3F));
        p.setColor(QPalette::ToolTipText, text);
        p.setColor(QPalette::Highlight, accent);
        p.setColor(QPalette::HighlightedText, Qt::white);
        p.setColor(QPalette::PlaceholderText, QColor(0x7A, 0x87, 0x9C));
        p.setColor(QPalette::Link, accent);
        p.setColor(QPalette::Disabled, QPalette::Text, QColor(0x6B, 0x76, 0x8A));
        p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(0x6B, 0x76, 0x8A));
        p.setColor(QPalette::Disabled, QPalette::WindowText, QColor(0x6B, 0x76, 0x8A));
    }
    return p;
}

QString build_stylesheet(const AppSettings& s, bool dark) {
    const bool glass = s.appearance.liquid_glass;
    const bool compact = s.appearance.compact;
    const QColor accent = accent_color(dark);
    const QColor text = dark ? QColor(0xE6, 0xED, 0xF7) : QColor(0x1B, 0x22, 0x33);
    const QColor muted = dark ? QColor(0x93, 0xA2, 0xB8) : QColor(0x5D, 0x68, 0x7B);
    const QColor border = dark ? QColor(0xFF, 0xFF, 0xFF, 0x22) : QColor(0x1B, 0x22, 0x33, 0x1C);
    const QColor input_bg = dark ? QColor(0xFF, 0xFF, 0xFF, 0x0C) : QColor(0xFF, 0xFF, 0xFF, 0xD8);
    const QColor btn_bg = dark ? QColor(0xFF, 0xFF, 0xFF, 0x0D) : QColor(0xFF, 0xFF, 0xFF, 0xE0);
    const QColor hover = dark ? QColor(0xFF, 0xFF, 0xFF, 0x18) : QColor(0x25, 0x63, 0xEB, 0x14);
    const QColor pressed = dark ? QColor(0xFF, 0xFF, 0xFF, 0x24) : QColor(0x25, 0x63, 0xEB, 0x26);
    const QColor sel_bg = dark ? QColor(0x4F, 0x8C, 0xFF, 0x55) : QColor(0x25, 0x63, 0xEB, 0x22);
    const QColor alt = dark ? QColor(0xFF, 0xFF, 0xFF, 0x06) : QColor(0x1B, 0x22, 0x33, 0x06);
    const QColor track = dark ? QColor(0xFF, 0xFF, 0xFF, 0x14) : QColor(0x1B, 0x22, 0x33, 0x14);

    QString qss;
    qss += QStringLiteral(
        "QToolBar { background: transparent; border: none; spacing: %1px; padding: 0px; }\n"
        "QToolButton { padding: %2px %3px; border-radius: 10px; border: 1px solid transparent; font-weight: 500; color: %4; }\n"
        "QToolButton:hover { background: %5; }\n"
        "QToolButton:pressed { background: %6; }\n"
        "QToolButton:disabled { color: %7; }\n"
        "QPushButton { padding: %2px %3px; border-radius: 9px; border: 1px solid %8; background: %9; color: %4; font-weight: 500; }\n"
        "QPushButton:hover { background: %5; }\n"
        "QPushButton:pressed { background: %6; }\n"
        "QPushButton:default { background: %10; color: white; border: 1px solid %10; }\n"
        "QPushButton:default:hover { background: %11; }\n"
        "QPushButton:disabled { color: %7; }\n"
        "QLineEdit, QComboBox, QSpinBox, QPlainTextEdit, QListWidget { border: 1px solid %8; border-radius: 9px; padding: %12px 9px; background: %13; color: %4; }\n"
        "QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QPlainTextEdit:focus { border: 1px solid %10; }\n"
        "QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled { color: %7; }\n"
        "QComboBox::drop-down { border: none; width: 22px; }\n"
        "QComboBox QAbstractItemView { border: 1px solid %8; border-radius: 8px; background: %14; color: %4; selection-background-color: %10; selection-color: white; padding: 4px; }\n"
        "QTableView { border: none; border-radius: 10px; background: transparent; color: %4; alternate-background-color: %15; selection-background-color: transparent; outline: none; }\n"
        "QTableView::item { padding: %16px 6px; border-radius: 6px; }\n"
        "QTableView::item:hover { background: %5; }\n"
        "QTableView::item:selected { background: %17; color: %4; }\n"
        "QHeaderView::section { background: transparent; border: none; border-bottom: 1px solid %8; padding: 7px 8px; font-weight: 600; color: %18; }\n"
        "QTableCornerButton::section { background: transparent; border: none; }\n"
        "QProgressBar { border: none; border-radius: 6px; background: %19; text-align: center; color: %4; min-height: 14px; font-size: 10px; }\n"
        "QProgressBar::chunk { border-radius: 6px; background: %10; }\n"
        "QStatusBar { background: transparent; color: %18; }\n"
        "QStatusBar::item { border: none; }\n"
        "QMenuBar { background: transparent; color: %4; }\n"
        "QMenuBar::item { padding: 5px 10px; border-radius: 6px; background: transparent; }\n"
        "QMenuBar::item:selected { background: %5; }\n"
        "QMenu { background: %14; color: %4; border: 1px solid %8; border-radius: 10px; padding: 5px; }\n"
        "QMenu::item { padding: 6px 22px 6px 14px; border-radius: 6px; }\n"
        "QMenu::item:selected { background: %10; color: white; }\n"
        "QMenu::separator { height: 1px; background: %8; margin: 4px 8px; }\n"
        "QTabWidget::pane { border: 1px solid %8; border-radius: 10px; top: -1px; }\n"
        "QTabBar::tab { padding: %2px 14px; border-radius: 8px; margin-right: 4px; color: %18; }\n"
        "QTabBar::tab:selected { background: %17; color: %4; font-weight: 600; }\n"
        "QCheckBox, QLabel { color: %4; }\n"
        "QCheckBox:disabled, QLabel:disabled { color: %7; }\n"
        "QGroupBox { border: 1px solid %8; border-radius: 10px; margin-top: 10px; padding-top: 8px; }\n"
        "QGroupBox::title { subcontrol-origin: margin; left: 10px; padding: 0 4px; color: %18; }\n"
        "QScrollArea { border: none; background: transparent; }\n"
        "QToolTip { background: %14; color: %4; border: 1px solid %8; padding: 4px 6px; }\n")
        .arg(compact ? 2 : 6)
        .arg(compact ? 2 : 6)
        .arg(compact ? 8 : 13)
        .arg(text.name())
        .arg(rgba(hover.red(), hover.green(), hover.blue(), hover.alphaF()))
        .arg(rgba(pressed.red(), pressed.green(), pressed.blue(), pressed.alphaF()))
        .arg(muted.name())
        .arg(rgba(border.red(), border.green(), border.blue(), border.alphaF()))
        .arg(rgba(btn_bg.red(), btn_bg.green(), btn_bg.blue(), btn_bg.alphaF()))
        .arg(accent.name())
        .arg(accent.lighter(dark ? 112 : 110).name())
        .arg(compact ? 2 : 5)
        .arg(rgba(input_bg.red(), input_bg.green(), input_bg.blue(), input_bg.alphaF()))
        .arg(dark ? QStringLiteral("#1B2433") : QStringLiteral("#FFFFFF"))
        .arg(rgba(alt.red(), alt.green(), alt.blue(), alt.alphaF()))
        .arg(compact ? 1 : 4)
        .arg(rgba(sel_bg.red(), sel_bg.green(), sel_bg.blue(), sel_bg.alphaF()))
        .arg(muted.name())
        .arg(rgba(track.red(), track.green(), track.blue(), track.alphaF()));

    if (glass) {
        const QString g1 = dark ? QStringLiteral("#152238") : QStringLiteral("#D4E4FF");
        const QString g2 = dark ? QStringLiteral("#2A1F45") : QStringLiteral("#EADFFF");
        const QString g3 = dark ? QStringLiteral("#10314A") : QStringLiteral("#CFF1FF");
        const QString panel = dark ? QStringLiteral("rgba(255, 255, 255, 0.075)") : QStringLiteral("rgba(255, 255, 255, 0.52)");
        const QString panel_border = dark ? QStringLiteral("rgba(255, 255, 255, 0.16)") : QStringLiteral("rgba(255, 255, 255, 0.72)");
        const QString pill = dark ? QStringLiteral("rgba(255, 255, 255, 0.10)") : QStringLiteral("rgba(255, 255, 255, 0.55)");
        const QString pill_border = dark ? QStringLiteral("rgba(255, 255, 255, 0.14)") : QStringLiteral("rgba(255, 255, 255, 0.75)");
        qss += QStringLiteral(
            "QMainWindow { background: qlineargradient(x1:0, y1:0, x2:1, y2:1, stop:0 %1, stop:0.5 %2, stop:1 %3); }\n"
            "QMainWindow > QWidget { background: transparent; }\n"
            "QWidget#centralWidget { background: transparent; }\n"
            "QFrame#sidebar, QFrame#navBar, QFrame#contentCard { background: %4; border: 1px solid %5; border-radius: 16px; }\n"
            "QFrame#toolbarCard { background: %4; border: 1px solid %5; border-radius: 16px; }\n"
            "QToolButton { background: %6; border: 1px solid %7; border-radius: 12px; }\n"
            "QToolButton:hover { background: %8; }\n"
            "QLineEdit { background: rgba(255, 255, 255, 0.45); border: 1px solid %7; border-radius: 12px; }\n"
            "QListWidget { background: transparent; border: none; }\n"
            "QListWidget::item { padding: 5px 6px; border-radius: 8px; }\n"
            "QListWidget::item:selected { background: %8; color: %9; }\n"
            "QListWidget::item:hover { background: %6; }\n"
            "QTableView { background: transparent; }\n"
            "QHeaderView::section { border-bottom: 1px solid %7; }\n"
            "QStatusBar { background: transparent; }\n"
            "QProgressBar { background: rgba(255, 255, 255, 0.35); }\n")
            .arg(g1, g2, g3, panel, panel_border, pill, pill_border, rgba(accent.red(), accent.green(), accent.blue(), 0.22), text.name());
        if (dark) {
            qss.replace(QStringLiteral("QLineEdit { background: rgba(255, 255, 255, 0.45);"),
                        QStringLiteral("QLineEdit { background: rgba(255, 255, 255, 0.10);"));
            qss.replace(QStringLiteral("QProgressBar { background: rgba(255, 255, 255, 0.35);"),
                        QStringLiteral("QProgressBar { background: rgba(255, 255, 255, 0.12);"));
        }
    }
    return qss;
}

} // namespace

namespace {
int g_system_dark = -1; // sampled once, before FreeRAR overrides the palette
}

bool effective_dark(const AppSettings& settings) {
    if (g_system_dark < 0) {
        g_system_dark = QGuiApplication::palette().color(QPalette::Window).lightness() < 128 ? 1 : 0;
    }
    switch (settings.appearance.theme) {
        case ThemeMode::Light: return false;
        case ThemeMode::Dark: return true;
        case ThemeMode::System:
        default:
            return g_system_dark == 1;
    }
}

QColor accent_color(bool dark) {
    return dark ? QColor(0x4F, 0x8C, 0xFF) : QColor(0x25, 0x63, 0xEB);
}

void apply_appearance(QApplication& app, const AppSettings& settings) {
    const bool dark = effective_dark(settings);

    if (QStyle* fusion = QStyleFactory::create(QStringLiteral("Fusion"))) {
        app.setStyle(fusion);
    }
    app.setPalette(build_palette(dark));
    app.setStyleSheet(build_stylesheet(settings, dark));
}
