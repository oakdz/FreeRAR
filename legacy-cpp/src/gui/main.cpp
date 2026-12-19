// FreeRAR GUI — application entry point
// SPDX-License-Identifier: GPL-3.0-or-later

#include "main_window.h"

#include <QApplication>
#include <QIcon>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QStyleFactory>

#include <clocale>

static QPixmap draw_app_icon(int size) {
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
    QPen pen(Qt::white, size * 0.055, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(body, size * 0.03, size * 0.03);

    // Open lid.
    p.drawLine(QPointF(m - size * 0.03, size * 0.40), QPointF(m + size * 0.07, size * 0.27));
    p.drawLine(QPointF(m + size * 0.07, size * 0.27), QPointF(size - m - size * 0.07, size * 0.27));
    p.drawLine(QPointF(size - m + size * 0.03, size * 0.40), QPointF(size - m - size * 0.07, size * 0.27));

    // Center band.
    p.drawLine(QPointF(size * 0.5, size * 0.40), QPointF(size * 0.5, size * 0.76));
    p.end();
    return pm;
}

int main(int argc, char** argv) {
    std::setlocale(LC_ALL, "");
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("FreeRAR"));
    QApplication::setApplicationVersion(QString::fromLatin1(freerar::kVersion));
    QApplication::setOrganizationName(QStringLiteral("FreeRAR"));
    QApplication::setDesktopFileName(QStringLiteral("io.github.freerar.FreeRAR"));

    if (QStyle* fusion = QStyleFactory::create(QStringLiteral("Fusion"))) {
        QApplication::setStyle(fusion);
    }

    QIcon icon;
    for (int s : {16, 24, 32, 48, 64, 128, 256}) icon.addPixmap(draw_app_icon(s));
    QApplication::setWindowIcon(icon);

    MainWindow window;
    window.show();

    const QStringList args = app.arguments();
    if (args.size() > 1) {
        const QString path = args.at(1);
        QMetaObject::invokeMethod(&window, [&window, path]() { window.openArchive(path); }, Qt::QueuedConnection);
    }
    return app.exec();
}
