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
    auto line = [&](qreal x1, qreal y1, qreal x2, qreal y2, qreal width, const QColor& c) {
        p.setPen(QPen(c, S(width), Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(S(x1), S(y1)), QPointF(S(x2), S(y2)));
    };

    // 7-Zip style black tile.
    fillRect(8, 8, 496, 496, 36, QColor(0x0a, 0x0a, 0x0a));

    // WinRAR style stack of three books: violet, blue, green.
    struct Book {
        qreal y;
        QColor cover, highlight, shade;
    };
    const Book books[3] = {
        {80, QColor(0x7b, 0x3f, 0xe4), QColor(0x9b, 0x6b, 0xf0), QColor(0x5c, 0x2b, 0xb8)},
        {166, QColor(0x1f, 0x6f, 0xeb), QColor(0x5b, 0x97, 0xf5), QColor(0x11, 0x4e, 0xa8)},
        {252, QColor(0x15, 0x80, 0x3d), QColor(0x3f, 0xa8, 0x66), QColor(0x0b, 0x5a, 0x29)},
    };
    for (const Book& b : books) {
        fillRect(72, b.y, 368, 86, 12, QColor(0xf2, 0xe3, 0xc2)); // page block
        fillRect(72, b.y, 280, 86, 12, b.cover);                   // cover
        line(96, b.y + 22, 328, b.y + 22, 6, b.highlight);
        line(96, b.y + 66, 328, b.y + 66, 7, b.shade);
        line(368, b.y + 24, 424, b.y + 24, 4, QColor(0xcb, 0xb5, 0x8d));
        line(368, b.y + 44, 424, b.y + 44, 4, QColor(0xcb, 0xb5, 0x8d));
        line(368, b.y + 64, 412, b.y + 64, 4, QColor(0xcb, 0xb5, 0x8d));
    }

    // Leather belt with a gold buckle.
    p.setPen(QPen(QColor(0x4a, 0x2a, 0x11), S(4)));
    p.setBrush(QColor(0x7a, 0x4a, 0x21));
    p.drawRoundedRect(QRectF(S(236), S(58), S(40), S(286)), S(6), S(6));
    p.setPen(QPen(QColor(0x8a, 0x5a, 0x00), S(5)));
    p.setBrush(QColor(0xe8, 0xb0, 0x19));
    p.drawRoundedRect(QRectF(S(198), S(168), S(116), S(78)), S(12), S(12));
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0x4a, 0x2b, 0x12));
    p.drawRoundedRect(QRectF(S(228), S(190), S(56), S(34)), S(5), S(5));

    // Bold blocky FR letters (7-Zip style).
    const QColor white(0xff, 0xff, 0xff);
    fillRect(101, 352, 44, 110, 0, white);
    fillRect(101, 352, 140, 38, 0, white);
    fillRect(101, 398, 108, 34, 0, white);
    fillRect(265, 352, 44, 110, 0, white);
    fillRect(265, 352, 146, 34, 0, white);
    fillRect(367, 352, 44, 78, 0, white);
    fillRect(265, 394, 146, 34, 0, white);
    QPolygonF leg;
    leg << QPointF(S(329), S(428)) << QPointF(S(375), S(428))
        << QPointF(S(411), S(462)) << QPointF(S(365), S(462));
    p.setPen(Qt::NoPen);
    p.setBrush(white);
    p.drawPolygon(leg);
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
