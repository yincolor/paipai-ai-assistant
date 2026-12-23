#include "core/config.h"
#include "core/i18n.h"
#include "core/pi_locator.h"
#include "ui/pi_setup_dialog.h"
#include "ui/app_icon.h"
#include "ui/main_window.h"
#include "ui/theme.h"

#include <QApplication>
#include <QFont>
#include <QMessageBox>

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

    QString piCommand;
    QString piError;
    if (!ada::piResolveConfiguredCommand(cfg.piCommand, &piCommand, &piError)) {
        const QStringList candidates = ada::piDiscoverCandidates(QStringLiteral("pi"));
        ada::PiSetupDialog dialog(candidates, piError);
        if (dialog.exec() != QDialog::Accepted || dialog.selectedCommand().isEmpty())
            return 0;
        piCommand = dialog.selectedCommand();
    }
    if (piCommand != cfg.piCommand) {
        cfg.piCommand = piCommand;
        if (!cfg.save()) {
            QMessageBox::warning(
                nullptr, ada::T("保存配置失败", "Failed to save configuration"),
                ada::T("无法保存 pi 命令路径设置，本次运行仍会使用已选择的路径。",
                       "Unable to save the pi command path setting; this run will still use the selected path."));
        }
    }

    ada::MainWindow window(cfg);
    window.show();
    return app.exec();
}
