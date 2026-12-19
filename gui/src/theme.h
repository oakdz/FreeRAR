// FreeRAR GUI — plain 7-Zip-style flat theme exposed to QML as `theme`
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QString>

class Theme : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool dark READ dark NOTIFY changed)
    Q_PROPERTY(bool compact READ compact NOTIFY changed)
    Q_PROPERTY(QString accent READ accent NOTIFY changed)
    Q_PROPERTY(QString accentHover READ accentHover NOTIFY changed)
    Q_PROPERTY(QString bg READ bg NOTIFY changed)
    Q_PROPERTY(QString panel READ panel NOTIFY changed)
    Q_PROPERTY(QString panelBorder READ panelBorder NOTIFY changed)
    Q_PROPERTY(QString toolbarBg READ toolbarBg NOTIFY changed)
    Q_PROPERTY(QString headerBg READ headerBg NOTIFY changed)
    Q_PROPERTY(QString filePaneBg READ filePaneBg NOTIFY changed)
    Q_PROPERTY(QString filePaneBorder READ filePaneBorder NOTIFY changed)
    Q_PROPERTY(QString text READ text NOTIFY changed)
    Q_PROPERTY(QString muted READ muted NOTIFY changed)
    Q_PROPERTY(QString inputBg READ inputBg NOTIFY changed)
    Q_PROPERTY(QString hover READ hover NOTIFY changed)
    Q_PROPERTY(QString altRow READ altRow NOTIFY changed)
    Q_PROPERTY(QString selection READ selection NOTIFY changed)
    Q_PROPERTY(QString selectionText READ selectionText NOTIFY changed)
    Q_PROPERTY(QString danger READ danger NOTIFY changed)
    Q_PROPERTY(QString buttonBg READ buttonBg NOTIFY changed)
    Q_PROPERTY(QString buttonBorder READ buttonBorder NOTIFY changed)
    Q_PROPERTY(QString dialogBg READ dialogBg NOTIFY changed)
    Q_PROPERTY(int rowHeight READ rowHeight NOTIFY changed)
    Q_PROPERTY(int radius READ radius NOTIFY changed)
    Q_PROPERTY(int buttonRadius READ buttonRadius NOTIFY changed)
    Q_PROPERTY(int inputRadius READ inputRadius NOTIFY changed)
    Q_PROPERTY(int rowRadius READ rowRadius NOTIFY changed)
    Q_PROPERTY(int dialogRadius READ dialogRadius NOTIFY changed)
    Q_PROPERTY(int badgeRadius READ badgeRadius NOTIFY changed)
public:
    explicit Theme(QObject* parent = nullptr);

    void setAppearance(bool dark, bool compact);

    bool dark() const { return dark_; }
    bool compact() const { return compact_; }
    QString accent() const { return dark_ ? QStringLiteral("#3399FF") : QStringLiteral("#0078D7"); }
    QString accentHover() const { return accent(); }
    QString bg() const { return dark_ ? QStringLiteral("#202020") : QStringLiteral("#F0F0F0"); }
    QString panel() const { return dark_ ? QStringLiteral("#2B2B2B") : QStringLiteral("#FFFFFF"); }
    QString panelBorder() const { return dark_ ? QStringLiteral("#555555") : QStringLiteral("#A0A0A0"); }
    QString toolbarBg() const { return dark_ ? QStringLiteral("#2B2B2B") : QStringLiteral("#F0F0F0"); }
    QString headerBg() const { return dark_ ? QStringLiteral("#333333") : QStringLiteral("#F0F0F0"); }
    QString filePaneBg() const { return dark_ ? QStringLiteral("#1E1E1E") : QStringLiteral("#FFFFFF"); }
    QString filePaneBorder() const { return panelBorder(); }
    QString text() const { return dark_ ? QStringLiteral("#EEEEEE") : QStringLiteral("#000000"); }
    QString muted() const { return dark_ ? QStringLiteral("#AAAAAA") : QStringLiteral("#404040"); }
    QString inputBg() const { return dark_ ? QStringLiteral("#1E1E1E") : QStringLiteral("#FFFFFF"); }
    QString hover() const { return dark_ ? QStringLiteral("#3A4A5A") : QStringLiteral("#E5F1FB"); }
    QString altRow() const { return dark_ ? QStringLiteral("#232323") : QStringLiteral("#F7F7F7"); }
    QString selection() const { return dark_ ? QStringLiteral("#2A6FB5") : QStringLiteral("#3399FF"); }
    QString selectionText() const { return QStringLiteral("#FFFFFF"); }
    QString danger() const { return dark_ ? QStringLiteral("#FF7A7A") : QStringLiteral("#C42B1C"); }
    QString buttonBg() const { return dark_ ? QStringLiteral("#3A3A3A") : QStringLiteral("#E1E1E1"); }
    QString buttonBorder() const { return dark_ ? QStringLiteral("#666666") : QStringLiteral("#ADADAD"); }
    QString dialogBg() const { return dark_ ? QStringLiteral("#2B2B2B") : QStringLiteral("#F0F0F0"); }
    int rowHeight() const { return compact_ ? 20 : 24; }
    int radius() const { return 0; }
    int buttonRadius() const { return 0; }
    int inputRadius() const { return 0; }
    int rowRadius() const { return 0; }
    int dialogRadius() const { return 0; }
    int badgeRadius() const { return 0; }

signals:
    void changed();

private:
    bool dark_ = false;
    bool compact_ = false;
};
