#include "core/config.h"
#include "core/i18n.h"
#include "ui/app_icon.h"
#include "ui/main_window.h"
#include "ui/theme.h"

#include <QApplication>
#include <QFont>

int main(int argc, char **argv)
{
    ada::i18nInit(argc, argv);
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("paipai-ai-assistant"));

    ada::AppConfig cfg;
    cfg.load();
    if (!ada::i18nForcedByCli() && !cfg.language.trimmed().isEmpty())
        ada::i18nSetLanguage(cfg.language);
    app.setApplicationDisplayName(ada::T("派派AI助手", "Paipai AI Assistant"));
    ada::applyTheme(cfg.theme);
    ada::installAppIcon(&app);

    QFont font = app.font();
    if (cfg.fontSize >= 8 && cfg.fontSize <= 32)
        font.setPointSize(cfg.fontSize);
    app.setFont(font);

    ada::MainWindow window(cfg);
    window.show();
    return app.exec();
}
