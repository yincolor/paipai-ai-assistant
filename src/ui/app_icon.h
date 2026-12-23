#pragma once

#include <QApplication>
#include <QIcon>
#include <QPixmap>
#include <QWidget>

namespace ada {

inline QIcon appIcon()
{
    QIcon icon;
    const QPixmap base(QStringLiteral(":/icon-theme/512x512/apps/paipai-ai-assistant.png"));
    if (base.isNull())
        return icon;
    for (int size : {16, 24, 32, 48, 64, 128, 256}) {
        icon.addPixmap(base.scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }
    icon.addPixmap(base);
    return icon;
}

inline void installAppIcon(QApplication *app, QWidget *window = nullptr)
{
    const QIcon icon = appIcon();
    if (icon.isNull())
        return;
    if (app)
        app->setWindowIcon(icon);
    if (window)
        window->setWindowIcon(icon);
}

} // namespace ada
