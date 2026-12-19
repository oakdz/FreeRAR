// FreeRAR GUI — Qt 6 / QML application entry point
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QApplication>
#include <QIcon>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QUrl>

#include "archive_controller.h"
#include "core_bridge.h"
#include "freerar_ffi.h"
#include "theme.h"

static QPixmap drawAppIcon(int size) {
    QPixmap pm(size, size);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    const qreal k = size / 512.0;
    auto S = [k](qreal v) { return v * k; };
    auto fillRect = [&](qreal x, qreal y, qreal w, qreal h, qreal r, const QColor& c) {
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        if (r > 0) {
            p.drawRoundedRect(QRectF(S(x), S(y), S(w), S(h)), S(r), S(r));
        } else {
            p.drawRect(QRectF(S(x), S(y), S(w), S(h)));
        }
    };
    auto vgrad = [&](qreal y0, qreal y1, const QColor& top, const QColor& mid, const QColor& bot) {
        QLinearGradient g(0, S(y0), 0, S(y1));
        g.setColorAt(0.0, top);
        g.setColorAt(0.45, mid);
        g.setColorAt(1.0, bot);
        return g;
    };

    // Old-school beveled black tile, square corners.
    fillRect(0, 0, 512, 512, 0, QColor(0x04, 0x04, 0x04));
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0x7c, 0x7c, 0x7c));
    QPolygonF bevelTL;
    bevelTL << QPointF(0, 0) << QPointF(S(512), 0) << QPointF(S(494), S(18))
            << QPointF(S(18), S(18)) << QPointF(S(18), S(494)) << QPointF(0, S(512));
    p.drawPolygon(bevelTL);
    p.setBrush(QColor(0x2a, 0x2a, 0x2a));
    QPolygonF bevelBR;
    bevelBR << QPointF(S(512), 0) << QPointF(S(512), S(512)) << QPointF(0, S(512))
            << QPointF(S(18), S(494)) << QPointF(S(494), S(494)) << QPointF(S(494), S(18));
    p.drawPolygon(bevelBR);
    p.setPen(QPen(QColor(0, 0, 0), S(5)));
    p.setBrush(QColor(0x0a, 0x0a, 0x0a));
    p.drawRect(QRectF(S(18), S(18), S(476), S(476)));

    // WinRAR style stack of three books (violet, blue, green).
    struct Book {
        qreal x, y, w, coverW;
        QColor top, mid, bot, stroke;
    };
    const Book books[3] = {
        {64, 64, 376, 288, QColor(0xb9, 0x9b, 0xff), QColor(0x77, 0x37, 0xd8), QColor(0x3f, 0x17, 0x90), QColor(0x14, 0x0b, 0x06)},
        {54, 154, 396, 306, QColor(0x8e, 0xc2, 0xff), QColor(0x22, 0x68, 0xd8), QColor(0x0d, 0x33, 0x8a), QColor(0x08, 0x10, 0x1e)},
        {62, 244, 384, 294, QColor(0x8b, 0xe0, 0xa0), QColor(0x18, 0x82, 0x3f), QColor(0x07, 0x4a, 0x22), QColor(0x06, 0x15, 0x0c)},
    };
    for (const Book& b : books) {
        p.setPen(QPen(b.stroke, S(8), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(vgrad(b.y, b.y + 90, QColor(0xff, 0xf6, 0xdc), QColor(0xe8, 0xd4, 0xad), QColor(0xcf, 0xb3, 0x83)));
        p.drawRoundedRect(QRectF(S(b.x), S(b.y), S(b.w), S(90)), S(8), S(8));
        p.setBrush(vgrad(b.y, b.y + 90, b.top, b.mid, b.bot));
        p.drawRoundedRect(QRectF(S(b.x), S(b.y), S(b.coverW), S(90)), S(8), S(8));
        // Glossy highlight stripe.
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, 56));
        p.drawRoundedRect(QRectF(S(b.x + 12), S(b.y + 10), S(b.coverW - 24), S(18)), S(6), S(6));
        // Page lines on the cream block.
        p.setPen(QPen(QColor(0x7d, 0x5a, 0x2a), S(5), Qt::SolidLine, Qt::RoundCap));
        const qreal px1 = b.x + b.coverW + 14;
        const qreal px2 = b.x + b.w - 12;
        p.drawLine(QPointF(S(px1), S(b.y + 28)), QPointF(S(px2), S(b.y + 28)));
        p.drawLine(QPointF(S(px1), S(b.y + 48)), QPointF(S(px2), S(b.y + 48)));
        p.drawLine(QPointF(S(px1), S(b.y + 68)), QPointF(S(px2 - 14), S(b.y + 68)));
    }

    // Leather belt with gold rivets.
    {
        QLinearGradient bg(S(230), 0, S(282), 0);
        bg.setColorAt(0.0, QColor(0x8a, 0x56, 0x26));
        bg.setColorAt(0.5, QColor(0x5e, 0x37, 0x16));
        bg.setColorAt(1.0, QColor(0x3e, 0x22, 0x0c));
        p.setPen(QPen(QColor(0x24, 0x13, 0x06), S(8)));
        p.setBrush(bg);
        p.drawRoundedRect(QRectF(S(230), S(46), S(52), S(294)), S(6), S(6));
        p.setPen(QPen(QColor(0x24, 0x13, 0x06), S(3)));
        p.setBrush(QColor(0xe0, 0xa4, 0x13));
        p.drawEllipse(QPointF(S(256), S(78)), S(6), S(6));
        p.drawEllipse(QPointF(S(256), S(310)), S(6), S(6));
    }

    // Gold buckle.
    p.setPen(QPen(QColor(0x2f, 0x1c, 0x00), S(8)));
    p.setBrush(vgrad(158, 244, QColor(0xff, 0xe3, 0x6b), QColor(0xe0, 0xa4, 0x13), QColor(0x9a, 0x64, 0x06)));
    p.drawRoundedRect(QRectF(S(190), S(158), S(132), S(86)), S(10), S(10));
    p.setPen(QPen(QColor(0x24, 0x13, 0x06), S(5)));
    p.setBrush(QColor(0x3a, 0x1f, 0x0c));
    p.drawRoundedRect(QRectF(S(222), S(181), S(68), S(40)), S(6), S(6));
    p.setPen(QPen(QColor(0x2f, 0x1c, 0x00), S(3)));
    p.setBrush(QColor(0xc9, 0x8a, 0x00));
    p.drawRoundedRect(QRectF(S(252), S(171), S(8), S(60)), S(4), S(4));

    // Old-school 3D extruded FR letters (7-Zip style).
    auto letters = [&](const QColor& c, qreal dx, qreal dy) {
        auto R = [&](qreal x, qreal y, qreal w, qreal h) {
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            p.drawRect(QRectF(S(x + dx), S(y + dy), S(w), S(h)));
        };
        R(101, 352, 44, 110);
        R(101, 352, 140, 38);
        R(101, 398, 108, 34);
        R(265, 352, 44, 110);
        R(265, 352, 146, 34);
        R(367, 352, 44, 78);
        R(265, 394, 146, 34);
        QPolygonF leg;
        leg << QPointF(S(329 + dx), S(428 + dy)) << QPointF(S(375 + dx), S(428 + dy))
            << QPointF(S(411 + dx), S(462 + dy)) << QPointF(S(365 + dx), S(462 + dy));
        p.drawPolygon(leg);
    };
    letters(QColor(0x7a, 0x7a, 0x7a), 7, 7);
    letters(QColor(0xff, 0xff, 0xff), 0, 0);
    p.end();
    return pm;
}

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("FreeRAR"));
    QApplication::setApplicationVersion(QString::fromLatin1(fr_version()));
    QApplication::setOrganizationName(QStringLiteral("FreeRAR"));
    QApplication::setDesktopFileName(QStringLiteral("io.github.freerar.FreeRAR"));
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QIcon icon;
    for (int s : {16, 24, 32, 48, 64, 128, 256}) icon.addPixmap(drawAppIcon(s));
    QApplication::setWindowIcon(icon);

    Theme theme;
    CoreBridge bridge;
    ArchiveController controller(&bridge, &theme);

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("controller"), &controller);
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    if (engine.rootObjects().isEmpty()) {
        return 1;
    }

    const QStringList args = app.arguments();
    if (args.size() > 1) {
        const QString path = args.at(1);
        QMetaObject::invokeMethod(&controller, [&controller, path]() { controller.openArchive(path); }, Qt::QueuedConnection);
    }
    return app.exec();
}
