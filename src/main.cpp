#include "core/config.h"
#include "ui/main_window.h"

#include <QApplication>
#include <QFont>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("paipai-ai-assistant"));
    app.setApplicationDisplayName(QStringLiteral("派派AI助手"));

    ada::AppConfig cfg;
    cfg.load();

    QFont font = app.font();
    if (cfg.fontSize >= 8 && cfg.fontSize <= 32)
        font.setPointSize(cfg.fontSize);
    app.setFont(font);

    ada::MainWindow window(cfg);
    window.show();
    return app.exec();
}
