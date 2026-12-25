#include "core/app_log.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/pi_locator.h"
#include "core/single_instance.h"
#include "ui/pi_setup_dialog.h"
#include "ui/app_icon.h"
#include "ui/main_window.h"
#include "ui/theme.h"

#include <QApplication>
#include <QMessageBox>

int main(int argc, char **argv)
{
    ada::i18nInit(argc, argv);
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("paipai-ai-assistant"));
    app.setApplicationVersion(QStringLiteral(APP_VERSION));
    ada::AppConfig cfg;
    cfg.load();
    if (!ada::i18nForcedByCli() && !cfg.language.trimmed().isEmpty())
        ada::i18nSetLanguage(cfg.language);
    app.setApplicationDisplayName(ada::T("派派AI助手", "Paipai AI Assistant"));
    ada::applyTheme(cfg.theme);
    ada::installAppIcon(&app);
    ada::applyAppFont(cfg.fontSize);

    ada::SingleInstance instance;
    if (!instance.tryAcquire()) {
        if (!instance.notifyPrimary(400, 3)) {
            QMessageBox::information(
                nullptr,
                ada::T("派派AI助手已在运行", "Paipai AI Assistant is already running"),
                ada::T("已有一个派派AI助手实例正在运行，请切换到已打开的窗口。",
                       "An instance of Paipai AI Assistant is already running. Please switch to that window."));
        }
        return 0;
    }

    ada::initAppLogging();
    ada::logInfo(QStringLiteral("启动 %1 %2").arg(app.applicationName(), app.applicationVersion()));

    QString piCommand;
    QString piError;
    if (!ada::piResolveConfiguredCommand(cfg.piCommand, &piCommand, &piError)) {
        ada::logWarning(QStringLiteral("pi 命令校验失败: ") + piError);
        const QStringList candidates = ada::piDiscoverCandidates(QStringLiteral("pi"));
        ada::PiSetupDialog dialog(candidates, piError);
        if (dialog.exec() != QDialog::Accepted || dialog.selectedCommand().isEmpty()) {
            ada::logInfo(QStringLiteral("用户取消 pi 命令选择，退出"));
            return 0;
        }
        piCommand = dialog.selectedCommand();
    }
    if (piCommand != cfg.piCommand) {
        cfg.piCommand = piCommand;
        if (!cfg.save()) {
            ada::logError(QStringLiteral("保存 pi 命令路径失败: ") + cfg.piCommand);
            QMessageBox::warning(
                nullptr, ada::T("保存配置失败", "Failed to save configuration"),
                ada::T("无法保存 pi 命令路径设置，本次运行仍会使用已选择的路径。",
                       "Unable to save the pi command path setting; this run will still use the selected path."));
        }
    }

    ada::MainWindow window(cfg);
    window.show();

    auto bringWindowToFront = [&window]() {
        if (window.isMinimized())
            window.showNormal();
        else
            window.show();
        window.raise();
        window.activateWindow();
        QApplication::alert(&window, 0);
    };
    QObject::connect(&instance, &ada::SingleInstance::activationRequested, &window,
                     [&instance, &bringWindowToFront]() {
                         instance.takeActivationPending();
                         ada::logInfo(QStringLiteral("收到新实例激活请求，将已有窗口置前"));
                         bringWindowToFront();
                     });
    if (instance.takeActivationPending()) {
        ada::logInfo(QStringLiteral("启动期间收到新实例激活请求，将已有窗口置前"));
        bringWindowToFront();
    }
    return app.exec();
}
