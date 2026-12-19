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
    QPainterPath bg;
    bg.addRoundedRect(QRectF(0, 0, size, size), size * 0.22, size * 0.22);
    QLinearGradient g(0, 0, 0, size);
    g.setColorAt(0.0, QColor(0x3b, 0x82, 0xf6));
    g.setColorAt(1.0, QColor(0x1d, 0x4e, 0xd8));
    p.fillPath(bg, g);
    const qreal m = size * 0.22;
    const QRectF body(m, size * 0.40, size - 2 * m, size * 0.36);
    p.setPen(QPen(Qt::white, size * 0.055, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(body, size * 0.03, size * 0.03);
    p.drawLine(QPointF(m - size * 0.03, size * 0.40), QPointF(m + size * 0.07, size * 0.27));
    p.drawLine(QPointF(m + size * 0.07, size * 0.27), QPointF(size - m - size * 0.07, size * 0.27));
    p.drawLine(QPointF(size - m + size * 0.03, size * 0.40), QPointF(size - m - size * 0.07, size * 0.27));
    p.drawLine(QPointF(size * 0.5, size * 0.40), QPointF(size * 0.5, size * 0.76));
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
