#include "ui/app_icon.h"
#include "ui/branch_dialog.h"
#include "ui/plugin_dialog.h"
#include "ui/chat_tab.h"
#include "ui/clipboard_history.h"
#include "ui/main_window.h"
#include "ui/message_bubble.h"
#include "ui/settings_dialog.h"
#include "ui/theme.h"
#include "ui/toast.h"
#include "ui/virtual_chat_view.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/session_history.h"
#include "core/util.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QMouseEvent>
#include <QTabWidget>
#include <QTableWidget>
#include <QElapsedTimer>
#include <QScrollBar>
#include <QThread>
#include <QDir>
#include <QFile>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>
#include <QTemporaryDir>

#include <cstdio>

#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); return 1; } } while (0)

static bool waitFor(const std::function<bool()> &pred, int timeoutMs = 4000)
{
    QElapsedTimer timer;
    timer.start();
    while (!pred()) {
        if (timer.elapsed() > timeoutMs)
            return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return true;
}

static QString makeSession(const QString &path)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text))
        return QString();
    QTextStream out(&f);
    out << "{\"type\":\"session\",\"version\":3,\"id\":\"hist-1\",\"cwd\":\"/tmp\"}\n";
    out << "{\"type\":\"message\",\"id\":\"u1\",\"parentId\":null,\"message\":{\"role\":\"user\",\"content\":\"hello history\"}}\n";
    out << "{\"type\":\"message\",\"id\":\"a1\",\"parentId\":\"u1\",\"message\":{\"role\":\"assistant\",\"content\":[{\"type\":\"text\",\"text\":\"# Answer\\n\\n**bold** text\"}]}}\n";
    return path;
}

int main(int argc, char **argv)
{
    QTemporaryDir configDir;
    CHECK(configDir.isValid());
    qputenv("XDG_CONFIG_HOME", configDir.path().toUtf8());
    QApplication app(argc, argv);
    CHECK(ada::AppConfig::configPath().startsWith(configDir.path()));
    ada::i18nSetLanguage(QStringLiteral("zh"));
    QTemporaryDir dir;
    CHECK(dir.isValid());

    // Clipboard history persistence + preview
    {
        ada::ClipboardHistory clip;
        clip.clear();
        clip.pushText(QStringLiteral("line one\nline two"));
        CHECK(clip.entries().size() == 1);
        CHECK(ada::ClipboardHistory::previewOf(clip.entries().first())
                  .contains(QStringLiteral("2 行")));
        CHECK(QFileInfo::exists(
            QDir(configDir.path()).filePath(QStringLiteral("paipai-ai-assistant/clipboard_history.txt"))));
        clip.clear();
        CHECK(clip.isEmpty());
    }

    ada::AppConfig cfg;
    cfg.piCommand = QStringLiteral(FAKE_PI_SCRIPT);
    cfg.cwd = dir.path();
    cfg.sessionDir = dir.filePath(QStringLiteral("sessions"));

    // Live session with fake pi
    const QString liveSession = dir.filePath(QStringLiteral("sessions/--tmp--/live.jsonl"));
    ada::ChatTab tab(cfg, liveSession);
    tab.resize(900, 600);
    tab.show();
    tab.start();
    CHECK(waitFor([&]() { return tab.isProcessRunning(); }));
    tab.setPromptText(QStringLiteral("hello"));
    tab.sendPrompt();
    CHECK(waitFor([&]() { return tab.chatList()->size() >= 2 &&
                                 !tab.isAgentRunning(); }));
    {
        bool found = false;
        for (int i = 0; i < tab.chatList()->size(); ++i) {
            auto m = tab.chatList()->at(i);
            if (m && m->role == ada::MsgRole::Assistant && m->text.contains(QStringLiteral("Echo: hello")))
                found = true;
        }
        CHECK(found);
    }

    tab.setPromptText(QStringLiteral("tool: ls"));
    tab.sendPrompt();
    CHECK(waitFor([&]() { return tab.chatList()->size() >= 4 &&
                                 !tab.isAgentRunning(); }));
    {
        int toolCount = 0;
        bool foundMerged = false;
        for (int i = 0; i < tab.chatList()->size(); ++i) {
            auto m = tab.chatList()->at(i);
            if (!m || m->role != ada::MsgRole::Tool)
                continue;
            ++toolCount;
            if (m->toolCallId == QStringLiteral("call_1") &&
                m->toolName == QStringLiteral("bash") && m->toolHasCall &&
                m->toolCallBody == QStringLiteral("ls") && m->toolHasResult &&
                m->toolResultBody.contains(QStringLiteral("tool output")) &&
                m->toolDurationMs == 12 && !m->toolError && !m->toolExpanded)
                foundMerged = true;
        }
        CHECK(foundMerged);
        CHECK(toolCount == 1);
    }

    // Error tool result: merged card auto-expanded and flagged as error.
    tab.setPromptText(QStringLiteral("tool-error: false"));
    tab.sendPrompt();
    CHECK(waitFor([&]() {
        if (tab.isAgentRunning())
            return false;
        for (int i = 0; i < tab.chatList()->size(); ++i) {
            auto m = tab.chatList()->at(i);
            if (m && m->role == ada::MsgRole::Tool && m->toolCallId == QStringLiteral("call_2") &&
                m->toolHasResult && m->toolError)
                return true;
        }
        return false;
    }));
    {
        int errorCards = 0;
        for (int i = 0; i < tab.chatList()->size(); ++i) {
            auto m = tab.chatList()->at(i);
            if (m && m->role == ada::MsgRole::Tool && m->toolCallId == QStringLiteral("call_2")) {
                ++errorCards;
                CHECK(m->toolName == QStringLiteral("bash"));
                CHECK(m->toolCallBody == QStringLiteral("false"));
                CHECK(m->toolResultBody.contains(QStringLiteral("tool error output")));
                CHECK(m->toolDurationMs == 5);
                CHECK(m->toolError);
                CHECK(m->toolExpanded);
            }
        }
        CHECK(errorCards == 1);
    }

    // Toolbar controls: models, thinking levels, auto flags, stats.
    {
        QComboBox *modelCombo = nullptr;
        QComboBox *thinkCombo = nullptr;
        CHECK(waitFor([&]() {
            for (QComboBox *c : tab.findChildren<QComboBox *>()) {
                if (c->count() == 2 && c->itemText(0).contains(QStringLiteral("Fake Model")))
                    modelCombo = c;
                if (c->count() == 3 && c->itemText(0) == QStringLiteral("off"))
                    thinkCombo = c;
            }
            return modelCombo && thinkCombo;
        }));
        CHECK(waitFor([&]() {
            for (QLabel *l : tab.findChildren<QLabel *>()) {
                if (l->text().contains(QStringLiteral("tok 1234")))
                    return true;
            }
            return false;
        }));
        thinkCombo->setCurrentIndex(thinkCombo->findText(QStringLiteral("low")));
        CHECK(waitFor([&]() { return tab.config().thinkingLevel == QStringLiteral("low"); }));
        const int otherIdx = modelCombo->findText(QStringLiteral("Other Model"), Qt::MatchContains);
        CHECK(otherIdx >= 0);
        modelCombo->setCurrentIndex(otherIdx);
        CHECK(waitFor([&]() { return tab.config().modelId == QStringLiteral("other-model"); }));
        const auto checks = tab.findChildren<QCheckBox *>();
        CHECK(checks.size() >= 2);
    }

    // Input history (Ctrl+Up/Down), slash command completion and composer key handling.
    {
        tab.setPromptText(QStringLiteral("hist-1"));
        tab.sendPrompt();
        CHECK(waitFor([&]() { return tab.chatList()->size() >= 7 && !tab.isAgentRunning(); }));
        QPlainTextEdit *composer = tab.findChild<QPlainTextEdit *>();
        CHECK(composer != nullptr);
        tab.setPromptText(QStringLiteral("draft"));
        QKeyEvent up(QEvent::KeyPress, Qt::Key_Up, Qt::ControlModifier);
        QCoreApplication::sendEvent(composer, &up);
        CHECK(tab.promptText() == QStringLiteral("hist-1"));
        QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::ControlModifier);
        QCoreApplication::sendEvent(composer, &down);
        CHECK(tab.promptText() == QStringLiteral("draft"));
        tab.setPromptText(QStringLiteral("/he"));
        QCoreApplication::processEvents(QEventLoop::AllEvents, 80);
        QKeyEvent tabKey(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
        QCoreApplication::sendEvent(composer, &tabKey);
        CHECK(tab.promptText() == QStringLiteral("/help"));
        tab.setPromptText(QString());
    }

    // Failed send rolls back the optimistic user bubble and restores composer text.
    {
        int usersBefore = 0;
        for (int i = 0; i < tab.chatList()->size(); ++i) {
            if (auto m = tab.chatList()->at(i); m && m->role == ada::MsgRole::User)
                ++usersBefore;
        }
        tab.setPromptText(QStringLiteral("fail: keep this text"));
        tab.sendPrompt();
        CHECK(waitFor([&]() {
            return tab.promptText() == QStringLiteral("fail: keep this text") &&
                   !tab.isAgentRunning();
        }));
        int usersAfter = 0;
        bool sawFailure = false;
        for (int i = 0; i < tab.chatList()->size(); ++i) {
            auto m = tab.chatList()->at(i);
            if (!m)
                continue;
            if (m->role == ada::MsgRole::User)
                ++usersAfter;
            if (m->role == ada::MsgRole::System &&
                m->text.contains(QStringLiteral("fake prompt failure")))
                sawFailure = true;
        }
        CHECK(usersAfter == usersBefore);
        CHECK(sawFailure);
        tab.setPromptText(QString());
    }

    // Running interaction: steer / follow-up queues, queue clear, abort restore, compact.
    {
        tab.setPromptText(QStringLiteral("hold please"));
        tab.sendPrompt();
        CHECK(waitFor([&]() { return tab.isAgentRunning(); }));
        CHECK(tab.steeringQueue().isEmpty());
        QToolButton *cwdBtn = tab.findChild<QToolButton *>(QStringLiteral("cwdButton"));
        CHECK(cwdBtn != nullptr);
        CHECK(!cwdBtn->isEnabled());
        CHECK(!cwdBtn->text().isEmpty());
        CHECK(cwdBtn->toolTip().contains(tab.sessionWorkingDirectory()));

        tab.setPromptText(QStringLiteral("steer one"));
        tab.sendPrompt();
        CHECK(waitFor([&]() { return tab.steeringQueue().contains(QStringLiteral("steer one")); }));

        tab.setPromptText(QStringLiteral("follow up one"));
        tab.sendFollowUp();
        CHECK(waitFor([&]() { return tab.followUpQueue().contains(QStringLiteral("follow up one")); }));

        tab.clearQueuedMessages();
        CHECK(waitFor([&]() {
            return tab.steeringQueue().isEmpty() && tab.followUpQueue().isEmpty();
        }));
        CHECK(waitFor([&]() {
            return tab.promptText().contains(QStringLiteral("steer one")) &&
                   tab.promptText().contains(QStringLiteral("follow up one"));
        }));
        tab.setPromptText(QString());

        tab.setPromptText(QStringLiteral("abort me"));
        tab.sendPrompt();
        CHECK(waitFor([&]() { return tab.steeringQueue().contains(QStringLiteral("abort me")); }));
        tab.abortAndClearQueue();
        CHECK(waitFor([&]() {
            return !tab.isAgentRunning() &&
                   tab.promptText().contains(QStringLiteral("abort me"));
        }));
        CHECK(tab.steeringQueue().isEmpty());
        CHECK(tab.followUpQueue().isEmpty());
        CHECK(waitFor([&]() { return cwdBtn->isEnabled(); }));
        tab.setPromptText(QString());

        tab.compactContext();
        CHECK(waitFor([&]() {
            for (int i = 0; i < tab.chatList()->size(); ++i) {
                auto m = tab.chatList()->at(i);
                if (m && m->role == ada::MsgRole::System &&
                    m->text.contains(QStringLiteral("150000")) &&
                    m->text.contains(QStringLiteral("32000")))
                    return true;
            }
            return false;
        }));
    }

    // Session search + Markdown export snapshot.
    {
        tab.setPromptText(QStringLiteral("searchable needle"));
        tab.sendPrompt();
        CHECK(waitFor([&]() {
            return !tab.isAgentRunning() && tab.isProcessRunning();
        }));
        CHECK(tab.findMatchCount() == 0);
        CHECK(tab.findInChat(QStringLiteral("searchable needle")) >= 2);
        const int firstRow = tab.currentFindRow();
        CHECK(firstRow >= 0);
        tab.findNext();
        CHECK(tab.currentFindRow() >= 0);
        tab.findPrevious();
        CHECK(tab.currentFindRow() == firstRow);
        tab.openFindBar();
        const QString md = tab.conversationMarkdown();
        CHECK(md.contains(QStringLiteral("searchable needle")));
        CHECK(md.contains(QStringLiteral("## ")));
    }

    // Terminal button opens the configured terminal in the session working directory.
    {
        const QString termDir = dir.filePath(QStringLiteral("term-cwd"));
        QDir().mkpath(termDir);
        const QString outFile = dir.filePath(QStringLiteral("term-pwd.txt"));
        const QString termScript = dir.filePath(QStringLiteral("fake-terminal.sh"));
        QFile tf(termScript);
        CHECK(tf.open(QIODevice::WriteOnly | QIODevice::Text));
        tf.write(QStringLiteral("#!/bin/sh\npwd > '").toUtf8() + outFile.toUtf8() +
                 QStringLiteral("'\n").toUtf8());
        tf.close();
        QFile::setPermissions(termScript, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        const QByteArray oldTerm = qgetenv("TERMINAL");
        qputenv("TERMINAL", termScript.toUtf8());

        ada::AppConfig termCfg = cfg;
        termCfg.cwd = termDir;
        ada::ChatTab termTab(termCfg);
        CHECK(termTab.sessionWorkingDirectory() == QDir(termDir).absolutePath());
        QToolButton *termBtn = nullptr;
        for (QToolButton *b : termTab.findChildren<QToolButton *>()) {
            if (b->toolTip().contains(QStringLiteral("打开终端")) ||
                b->toolTip().contains(QStringLiteral("Open terminal")))
                termBtn = b;
        }
        CHECK(termBtn != nullptr);
        CHECK(!termBtn->icon().isNull());
        CHECK(termBtn->text().isEmpty());
        termBtn->click();
        if (oldTerm.isNull())
            qunsetenv("TERMINAL");
        else
            qputenv("TERMINAL", oldTerm);
        CHECK(waitFor([&]() {
            QFile f(outFile);
            if (!f.open(QIODevice::ReadOnly))
                return false;
            const QString p = QString::fromUtf8(f.readAll()).trimmed();
            return !p.isEmpty() && QDir(p).absolutePath() == QDir(termDir).absolutePath();
        }, 3000));
    }

    // Working directory button: shows the per-tab directory; fresh sessions can
    // switch directory (restarting pi there), while existing sessions must fork.
    {
        const QString cwdOne = dir.filePath(QStringLiteral("cwd-one"));
        const QString cwdTwo = dir.filePath(QStringLiteral("cwd-two"));
        QDir().mkpath(cwdOne);
        QDir().mkpath(cwdTwo);
        ada::AppConfig cwdCfg = cfg;
        cwdCfg.cwd = cwdOne;
        ada::ChatTab cwdTab(cwdCfg);
        cwdTab.resize(700, 400);
        cwdTab.show();
        cwdTab.start();
        CHECK(waitFor([&]() { return cwdTab.isProcessRunning(); }));
        QToolButton *cwdBtn = cwdTab.findChild<QToolButton *>(QStringLiteral("cwdButton"));
        CHECK(cwdBtn != nullptr);
        CHECK(cwdBtn->isEnabled());
        CHECK(cwdBtn->toolTip().contains(QDir(cwdOne).absolutePath()));
        CHECK(cwdTab.sessionWorkingDirectory() == QDir(cwdOne).absolutePath());
        CHECK(!cwdTab.hasConversationHistory());
        CHECK(cwdTab.changeWorkingDirectory(cwdTwo));
        CHECK(cwdTab.sessionWorkingDirectory() == QDir(cwdTwo).absolutePath());
        CHECK(cwdBtn->toolTip().contains(QDir(cwdTwo).absolutePath()));
        CHECK(waitFor([&]() { return cwdTab.isProcessRunning(); }));
        cwdTab.stop();
    }

    // Failed send also restores attachments; rename queued before state ready succeeds.
    {
        const QString pngPath = dir.filePath(QStringLiteral("fail-dot.png"));
        QFile png(pngPath);
        CHECK(png.open(QIODevice::WriteOnly));
        const QByteArray pngData = QByteArray::fromBase64(
            "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAusB9Wl2nGQAAAAASUVORK5CYII=");
        CHECK(png.write(pngData) == pngData.size());
        png.close();
        ada::ChatTab failTab(cfg);
        failTab.resize(700, 400);
        failTab.show();
        failTab.start();
        CHECK(waitFor([&]() { return failTab.isProcessRunning(); }));
        QString attachErr;
        CHECK(failTab.addAttachment(pngPath, &attachErr));
        CHECK(failTab.attachmentCount() == 1);
        failTab.setPromptText(QStringLiteral("fail: keep attachment"));
        failTab.sendPrompt();
        CHECK(waitFor([&]() {
            return failTab.promptText() == QStringLiteral("fail: keep attachment") &&
                   failTab.attachmentCount() == 1 && !failTab.isAgentRunning();
        }));
        failTab.setPromptText(QString());
        failTab.renameSession(QStringLiteral("renamed queued session"));
        CHECK(waitFor([&]() { return failTab.title() == QStringLiteral("renamed queued session"); }));
        failTab.stop();
    }

    // Extension UI: persistent status/widget, non-modal dialog timeout and cleanup.
    {
        ada::ChatTab extTab(cfg, dir.filePath(QStringLiteral("sessions/--tmp--/ext.jsonl")));
        extTab.resize(600, 400);
        extTab.show();
        extTab.start();
        CHECK(waitFor([&]() { return extTab.isProcessRunning(); }));

        extTab.setPromptText(QStringLiteral("ext"));
        extTab.sendPrompt();
        CHECK(waitFor([&]() {
            return extTab.extensionStatusText().contains(QStringLiteral("Extension status")) &&
                   extTab.extensionWidgetText().contains(QStringLiteral("Widget line 1"));
        }));
        CHECK(!extTab.extensionStatusText().contains(QChar(0x1B)));
        CHECK(!extTab.extensionStatusText().contains(QStringLiteral("[32m")));
        {
            QLabel *statusLabel = extTab.findChild<QLabel *>(QStringLiteral("extensionStatusLabel"));
            CHECK(statusLabel != nullptr);
            CHECK(statusLabel->isVisible());
            CHECK(statusLabel->toolTip().contains(QStringLiteral("Extension status")));
        }
        CHECK(!extTab.extensionWidgetText().contains(QChar(0x1B)));
        CHECK(!extTab.extensionWidgetText().contains(QStringLiteral("[1m")));
        CHECK(waitFor([&]() { return !extTab.isAgentRunning(); }));

        bool sawWaiting = false;
        bool sawWaitingCleared = false;
        QObject::connect(&extTab, &ada::ChatTab::extensionInteractionChanged,
                         [&](bool waiting) {
                             if (waiting)
                                 sawWaiting = true;
                             else
                                 sawWaitingCleared = true;
                         });
        extTab.setPromptText(QStringLiteral("ext-dialog"));
        extTab.sendPrompt();
        CHECK(waitFor([&]() { return extTab.pendingExtensionDialogCount() == 1; }));
        CHECK(sawWaiting);
        CHECK(extTab.isWaitingForExtension());
        {
            QDialog *dlg = extTab.findChild<QDialog *>();
            CHECK(dlg != nullptr);
            CHECK(dlg->windowTitle().contains(QStringLiteral("Extension confirm")));
            CHECK(dlg->windowTitle().contains(QStringLiteral(" — ")));
        }
        CHECK(waitFor([&]() { return !extTab.isAgentRunning(); }));

        extTab.setPromptText(QStringLiteral("ext-timeout"));
        extTab.sendPrompt();
        CHECK(waitFor([&]() { return extTab.pendingExtensionDialogCount() == 2; }));
        CHECK(waitFor([&]() { return extTab.pendingExtensionDialogCount() == 1; }, 1500));
        extTab.stop();
        CHECK(extTab.pendingExtensionDialogCount() == 0);
        CHECK(!extTab.isWaitingForExtension());
        CHECK(sawWaitingCleared);
    }

    // Plugin dialog output: split UTF-8 chunks + ANSI/CR must not garble.
    {
        const QString script = dir.filePath(QStringLiteral("plugin_emit.py"));
        QFile sf(script);
        CHECK(sf.open(QIODevice::WriteOnly));
        const QString scriptText = QStringLiteral(
            "#!/usr/bin/env python3\n"
            "import sys, time\n"
            "text = 'User packages:\\n  npm:\u4e2d\u6587\u63d2\u4ef6\\n    /tmp/\u8def\u5f84\\n'\n"
            "data = b'\\x1b[32m' + text.encode('utf-8') + b'\\x1b[0m'\n"
            "for i in range(0, len(data), 2):\n"
            "    sys.stdout.buffer.write(data[i:i+2])\n"
            "    sys.stdout.buffer.flush()\n"
            "    time.sleep(0.002)\n");
        sf.write(scriptText.toUtf8());
        sf.close();
        ada::AppConfig pcfg = cfg;
        pcfg.piCommand = QStringLiteral("python3 ") + script;
        ada::PluginDialog dlg(pcfg);
        CHECK(dlg.isBusy());
        CHECK(waitFor([&]() { return !dlg.isBusy(); }));
        const QString out = dlg.outputText();
        CHECK(out.contains(QStringLiteral("\u4e2d\u6587\u63d2\u4ef6")));
        CHECK(out.contains(QStringLiteral("/tmp/\u8def\u5f84")));
        CHECK(!out.contains(QChar(0xFFFD)));
        CHECK(!out.contains(QLatin1Char('\x1b')));
        CHECK(!out.contains(QStringLiteral("[32m")));
        QListWidget *plist = dlg.findChild<QListWidget *>();
        CHECK(plist != nullptr);
        CHECK(plist->count() == 1);
    }

    // Application icon provides small titlebar sizes.
    {
        const QIcon icon = ada::appIcon();
        CHECK(!icon.isNull());
        bool hasSmall = false;
        for (const QSize &sz : icon.availableSizes()) {
            if (sz.width() == 16 || sz.width() == 24 || sz.width() == 32)
                hasSmall = true;
        }
        CHECK(hasSmall);
    }

    // Settings dialog fields and branch dialog listing.
    {
        ada::SettingsDialog dlg(cfg);
        QTabWidget *tabs = dlg.findChild<QTabWidget *>(QStringLiteral("settingsTabs"));
        CHECK(tabs != nullptr);
        CHECK(tabs->count() == 5);
        CHECK(tabs->tabText(0) == QStringLiteral("常规"));
        CHECK(tabs->tabText(1) == QStringLiteral("会话"));
        CHECK(tabs->tabText(2) == QStringLiteral("Pi"));
        CHECK(tabs->tabText(3) == QStringLiteral("快捷键"));
        CHECK(tabs->tabText(4) == QStringLiteral("关于"));
        QTableWidget *shortcuts = dlg.findChild<QTableWidget *>(QStringLiteral("shortcutsTable"));
        CHECK(shortcuts != nullptr);
        CHECK(shortcuts->rowCount() == 9);
        CHECK(shortcuts->columnCount() == 2);
        CHECK(shortcuts->item(0, 0) && shortcuts->item(0, 0)->text() == QStringLiteral("Enter"));
        CHECK(shortcuts->item(0, 1) && !shortcuts->item(0, 1)->text().isEmpty());
        QLabel *aboutTitle = dlg.findChild<QLabel *>(QStringLiteral("aboutTitle"));
        CHECK(aboutTitle && aboutTitle->text() == QStringLiteral("派派AI助手"));
        QLabel *aboutVersion = dlg.findChild<QLabel *>(QStringLiteral("aboutVersion"));
        CHECK(aboutVersion && aboutVersion->text().contains(QStringLiteral("版本")));
        QLabel *aboutDescription = dlg.findChild<QLabel *>(QStringLiteral("aboutDescription"));
        CHECK(aboutDescription && !aboutDescription->text().isEmpty());
        QLabel *aboutLink = dlg.findChild<QLabel *>(QStringLiteral("aboutGithubLink"));
        CHECK(aboutLink && aboutLink->text().contains(
                              QStringLiteral("https://github.com/yincolor/paipai-ai-assistant")));
        CHECK(aboutLink->openExternalLinks());
        ada::i18nSetLanguage(QStringLiteral("en"));
        {
            ada::SettingsDialog enDlg(cfg);
            QTabWidget *enTabs = enDlg.findChild<QTabWidget *>(QStringLiteral("settingsTabs"));
            CHECK(enTabs != nullptr);
            CHECK(enTabs->tabText(0) == QStringLiteral("General"));
            CHECK(enTabs->tabText(1) == QStringLiteral("Sessions"));
            CHECK(enTabs->tabText(2) == QStringLiteral("Pi"));
            CHECK(enTabs->tabText(3) == QStringLiteral("Shortcuts"));
            CHECK(enTabs->tabText(4) == QStringLiteral("About"));
            QLabel *enTitle = enDlg.findChild<QLabel *>(QStringLiteral("aboutTitle"));
            CHECK(enTitle && enTitle->text() == QStringLiteral("Paipai AI Assistant"));
            QLabel *enDesc = enDlg.findChild<QLabel *>(QStringLiteral("aboutDescription"));
            CHECK(enDesc && enDesc->text().contains(QStringLiteral("desktop client")));
        }
        ada::i18nSetLanguage(QStringLiteral("zh"));
        QLineEdit *piEdit = dlg.findChild<QLineEdit *>(QStringLiteral("piCommand"));
        CHECK(piEdit != nullptr);
        CHECK(piEdit->text() == cfg.piCommand);
        QSpinBox *fs = dlg.findChild<QSpinBox *>(QStringLiteral("fontSize"));
        CHECK(fs != nullptr);
        CHECK(fs->value() == cfg.fontSize);
        QComboBox *lang = dlg.findChild<QComboBox *>(QStringLiteral("language"));
        CHECK(lang != nullptr);
        CHECK(lang->count() == 2);
        QComboBox *themeCombo = dlg.findChild<QComboBox *>(QStringLiteral("theme"));
        CHECK(themeCombo != nullptr);
        CHECK(themeCombo->count() == 3);
        CHECK(themeCombo->findData(QStringLiteral("system")) >= 0);
        CHECK(themeCombo->findData(QStringLiteral("light")) >= 0);
        CHECK(themeCombo->findData(QStringLiteral("dark")) >= 0);

        const QString branchPath = dir.filePath(QStringLiteral("sessions/--tmp--/branches.jsonl"));
        QDir().mkpath(QFileInfo(branchPath).absolutePath());
        QFile bf(branchPath);
        CHECK(bf.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream bout(&bf);
        bout << "{\"type\":\"session\",\"version\":3,\"id\":\"bs\",\"cwd\":\"/tmp\"}\n";
        bout << "{\"type\":\"message\",\"id\":\"u1\",\"parentId\":null,\"message\":{\"role\":\"user\",\"content\":\"root\"}}\n";
        bout << "{\"type\":\"message\",\"id\":\"a1\",\"parentId\":\"u1\",\"message\":{\"role\":\"assistant\",\"content\":[{\"type\":\"text\",\"text\":\"root answer\"}]}}\n";
        bout << "{\"type\":\"message\",\"id\":\"u2a\",\"parentId\":\"a1\",\"message\":{\"role\":\"user\",\"content\":\"branch A\"}}\n";
        bout << "{\"type\":\"message\",\"id\":\"a2a\",\"parentId\":\"u2a\",\"message\":{\"role\":\"assistant\",\"content\":[{\"type\":\"text\",\"text\":\"answer A\"}]}}\n";
        bout << "{\"type\":\"message\",\"id\":\"u2b\",\"parentId\":\"a1\",\"message\":{\"role\":\"user\",\"content\":\"branch B\"}}\n";
        bout << "{\"type\":\"message\",\"id\":\"a2b\",\"parentId\":\"u2b\",\"message\":{\"role\":\"assistant\",\"content\":[{\"type\":\"text\",\"text\":\"answer B\"}]}}\n";
        bf.close();
        ada::BranchDialog bd(branchPath);
        QListWidget *blist = bd.findChild<QListWidget *>();
        CHECK(blist != nullptr);
        CHECK(blist->count() == 2);
    }

    // Forked session: --fork creates a new session and emits forkFinished.
    {
        const QString srcPath = makeSession(dir.filePath(QStringLiteral("sessions/--tmp--/fork-src.jsonl")));
        ada::ChatTab forkTab(cfg, srcPath);
        forkTab.setForkSource(srcPath, true);
        QString forkOld;
        QString forkNew;
        bool forkDelete = false;
        QObject::connect(&forkTab, &ada::ChatTab::forkFinished, &forkTab,
                         [&](const QString &oldPath, const QString &newPath, bool del) {
            forkOld = oldPath;
            forkNew = newPath;
            forkDelete = del;
        });
        forkTab.resize(600, 400);
        forkTab.show();
        forkTab.start();
        CHECK(waitFor([&]() { return !forkNew.isEmpty(); }));
        CHECK(forkOld == srcPath);
        CHECK(forkNew != srcPath);
        CHECK(forkNew.endsWith(QStringLiteral(".fork.jsonl")));
        CHECK(forkDelete);
        CHECK(QFileInfo::exists(forkNew));
        forkTab.stop();
    }

    // Lazy history tool cards: merging, on-demand JSONL hydration, tiered preview,
    // error auto-expansion, collapse-all preference persistence.
    {
        const QString lazyPath = dir.filePath(QStringLiteral("sessions/--tmp--/lazy-tool.jsonl"));
        QDir().mkpath(QFileInfo(lazyPath).absolutePath());
        const QString bigResult = QString(10000, QLatin1Char('B')) + QStringLiteral("HISTORY_END");
        QFile lf(lazyPath);
        CHECK(lf.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream lout(&lf);
        lout << "{\"type\":\"session\",\"version\":3,\"id\":\"lazy-sess\",\"cwd\":\"/tmp\"}\n";
        lout << "{\"type\":\"message\",\"id\":\"u1\",\"parentId\":null,\"message\":{\"role\":\"user\",\"content\":\"hello lazy\"}}\n";
        lout << "{\"type\":\"message\",\"id\":\"a1\",\"parentId\":\"u1\",\"message\":{\"role\":\"assistant\",\"content\":[{\"type\":\"thinking\",\"thinking\":\"secret history thought\"},{\"type\":\"toolCall\",\"id\":\"call_h1\",\"name\":\"bash\",\"arguments\":{\"command\":\"echo hi\"}}]}}\n";
        lout << "{\"type\":\"message\",\"id\":\"tr1\",\"parentId\":\"a1\",\"message\":{\"role\":\"toolResult\",\"toolCallId\":\"call_h1\",\"toolName\":\"bash\",\"isError\":false,\"durationMs\":12,\"content\":[{\"type\":\"text\",\"text\":\"" << bigResult << "\"}]}}\n";
        lout << "{\"type\":\"message\",\"id\":\"a2\",\"parentId\":\"tr1\",\"message\":{\"role\":\"assistant\",\"content\":[{\"type\":\"toolCall\",\"id\":\"call_h2\",\"name\":\"bash\",\"arguments\":{\"command\":\"bad\"}}]}}\n";
        lout << "{\"type\":\"message\",\"id\":\"tr2\",\"parentId\":\"a2\",\"message\":{\"role\":\"toolResult\",\"toolCallId\":\"call_h2\",\"toolName\":\"bash\",\"isError\":true,\"durationMs\":5,\"content\":[{\"type\":\"text\",\"text\":\"history error\"}]}}\n";
        lout << "{\"type\":\"message\",\"id\":\"a3\",\"parentId\":\"tr2\",\"message\":{\"role\":\"assistant\",\"content\":[{\"type\":\"text\",\"text\":\"final response\"}]}}\n";
        lf.close();

        ada::ChatTab lazyTab(cfg, lazyPath);
        lazyTab.resize(900, 600);
        lazyTab.show();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 80);
        ada::ChatMessagePtr normalCard;
        ada::ChatMessagePtr errorCard;
        ada::ChatMessagePtr thinkMsg;
        ada::ChatMessagePtr finalMsg;
        for (int i = 0; i < lazyTab.chatList()->size(); ++i) {
            auto m = lazyTab.chatList()->at(i);
            if (!m)
                continue;
            if (m->role == ada::MsgRole::Tool && m->toolCallId == QStringLiteral("call_h1"))
                normalCard = m;
            if (m->role == ada::MsgRole::Tool && m->toolCallId == QStringLiteral("call_h2"))
                errorCard = m;
            if (m->role == ada::MsgRole::Assistant && m->thinkingLength > 0)
                thinkMsg = m;
            if (m->role == ada::MsgRole::Assistant && m->textLength == QStringLiteral("final response").size())
                finalMsg = m;
        }
        CHECK(normalCard != nullptr);
        CHECK(errorCard != nullptr);
        CHECK(thinkMsg != nullptr);
        CHECK(finalMsg != nullptr);
        CHECK(normalCard->toolName == QStringLiteral("bash"));
        CHECK(normalCard->toolHasCall && normalCard->toolHasResult);
        CHECK(normalCard->toolCallBody.isEmpty());
        CHECK(normalCard->toolResultBody.isEmpty());
        CHECK(normalCard->lazyToolCall.pending);
        CHECK(normalCard->lazyToolResult.pending);
        CHECK(normalCard->toolCallLength == QStringLiteral("echo hi").size());
        CHECK(normalCard->toolResultLength == bigResult.size());
        CHECK(!normalCard->toolExpanded);
        CHECK(errorCard->toolError);
        CHECK(errorCard->toolExpanded);
        CHECK(thinkMsg->thinking.isEmpty());
        CHECK(thinkMsg->lazyThinking.pending);
        CHECK(thinkMsg->thinkingExpanded == false);
        CHECK(finalMsg->text == QStringLiteral("final response"));

        // Expanded normal tool card hydrates its call/result from JSONL.
        int normalRow = lazyTab.chatList()->indexOf(normalCard);
        CHECK(normalRow >= 0);
        lazyTab.chatView()->scrollToRow(normalRow);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 80);
        ada::MessageBubble *normalBubble = nullptr;
        for (ada::MessageBubble *b : lazyTab.chatView()->viewport()->findChildren<ada::MessageBubble *>()) {
            if (b->message() == normalCard) {
                normalBubble = b;
                break;
            }
        }
        CHECK(normalBubble != nullptr);
        QToolButton *normalToggle = normalBubble->findChild<QToolButton *>(QStringLiteral("toolToggle"));
        CHECK(normalToggle != nullptr);
        normalToggle->click();
        CHECK(waitFor([&]() {
            return normalCard->toolCallBody == QStringLiteral("echo hi") &&
                   normalCard->toolResultBody == bigResult;
        }));
        QCoreApplication::processEvents(QEventLoop::AllEvents, 80);
        bool sawCallHeader = false;
        bool sawResultHeader = false;
        bool sawEndMarker = false;
        for (QLabel *l : normalBubble->findChildren<QLabel *>()) {
            if (l->text().contains(QStringLiteral("调用:")))
                sawCallHeader = true;
            if (l->text().contains(QStringLiteral("结果:")))
                sawResultHeader = true;
            if (l->text().contains(QStringLiteral("HISTORY_END")))
                sawEndMarker = true;
        }
        CHECK(sawCallHeader);
        CHECK(sawResultHeader);
        CHECK(!sawEndMarker);
        QToolButton *normalMore = normalBubble->findChild<QToolButton *>(QStringLiteral("toolMore"));
        CHECK(normalMore != nullptr);
        CHECK(normalMore->isVisible());
        normalMore->click();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 80);
        sawEndMarker = false;
        for (QLabel *l : normalBubble->findChildren<QLabel *>()) {
            if (l->text().contains(QStringLiteral("HISTORY_END")))
                sawEndMarker = true;
        }
        CHECK(sawEndMarker);

        const QString md = lazyTab.conversationMarkdown();
        CHECK(!md.contains(QStringLiteral("call_h1")));
        CHECK(md.contains(QStringLiteral("调用:")));
        CHECK(md.contains(QStringLiteral("结果:")));
        CHECK(md.contains(QStringLiteral("HISTORY_END")));

        // "全部折叠" button sits left of Compact and persists per-session mode.
        QPushButton *collapseBtn = nullptr;
        for (QPushButton *b : lazyTab.findChildren<QPushButton *>()) {
            if (b->text().contains(QStringLiteral("全部折叠")))
                collapseBtn = b;
        }
        CHECK(collapseBtn != nullptr);
        collapseBtn->click();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 80);
        CHECK(normalCard->toolExpanded == false);
        CHECK(errorCard->toolExpanded == false);
        CHECK(thinkMsg->thinkingExpanded == false);
        CHECK(lazyTab.foldMode() == QStringLiteral("collapsed"));
        CHECK(lazyTab.config().sessionFoldMode(lazyPath) == QStringLiteral("collapsed"));

        // Reopen with the persisted preference: error result stays collapsed.
        ada::AppConfig collapsedCfg = lazyTab.config();
        ada::ChatTab collapsedTab(collapsedCfg, lazyPath);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 80);
        CHECK(collapsedTab.foldMode() == QStringLiteral("collapsed"));
        bool sawCollapsedError = false;
        for (int i = 0; i < collapsedTab.chatList()->size(); ++i) {
            auto m = collapsedTab.chatList()->at(i);
            if (m && m->role == ada::MsgRole::Tool && m->toolCallId == QStringLiteral("call_h2")) {
                sawCollapsedError = true;
                CHECK(m->toolError);
                CHECK(!m->toolExpanded);
            }
        }
        CHECK(sawCollapsedError);
    }

    // History session: virtual view must show the last row fully when scrolled to bottom.
    const QString histPath = makeSession(dir.filePath(QStringLiteral("sessions/--tmp--/hist.jsonl")));
    CHECK(!histPath.isEmpty());
    ada::ChatTab hist(cfg, histPath);
    hist.resize(900, 600);
    hist.show();
    hist.start();
    CHECK(waitFor([&]() { return hist.chatList()->size() >= 2; }));
    hist.chatView()->scrollToBottom();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 30);
    waitFor([]() { return false; }, 120);
    {
        QScrollBar *sb = hist.chatView()->verticalScrollBar();
        CHECK(sb->value() == sb->maximum());
        const QRect r = hist.chatView()->rowViewportRect(hist.chatList()->size() - 1);
        CHECK(r.isValid());
        CHECK(r.bottom() <= hist.chatView()->viewport()->height());
    }

    // Deferred history load shows a loading page and reveals the chat view afterwards.
    {
        ada::ChatTab deferred(cfg, histPath, nullptr, true);
        deferred.resize(900, 600);
        deferred.show();
        CHECK(deferred.isHistoryLoading());
        QLabel *loadingLabel = deferred.findChild<QLabel *>(QStringLiteral("historyLoadingLabel"));
        CHECK(loadingLabel != nullptr);
        CHECK(loadingLabel->text().contains(QStringLiteral("加载")));
        CHECK(deferred.chatList()->size() == 0);
        CHECK(waitFor([&]() {
            return !deferred.isHistoryLoading() && deferred.chatList()->size() >= 2;
        }, 2000));
        QCoreApplication::processEvents(QEventLoop::AllEvents, 30);
        CHECK(deferred.chatView()->isVisible());
    }

    // Clicking a session row must open it (regression: double-click/single-click).
    {
        ada::MainWindow mw(cfg);
        mw.show();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QListWidget *list = mw.findChild<QListWidget *>();
        CHECK(list != nullptr);
        CHECK(waitFor([&]() { return list->count() > 0; }, 2000));
        QListWidgetItem *target = nullptr;
        for (int i = 0; i < list->count(); ++i) {
            QListWidgetItem *it = list->item(i);
            if (it->data(Qt::UserRole).toString() == histPath) {
                target = it;
                break;
            }
        }
        CHECK(target != nullptr);
        list->scrollToItem(target);
        const QPoint pos = list->visualItemRect(target).center();
        const QPointF globalPos = list->viewport()->mapToGlobal(pos);
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(pos), globalPos, Qt::LeftButton,
                          Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(list->viewport(), &press);
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(pos), globalPos, Qt::LeftButton,
                            Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(list->viewport(), &release);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 100);
        QTabWidget *tabs = mw.findChild<QTabWidget *>();
        CHECK(tabs != nullptr);
        auto *opened = qobject_cast<ada::ChatTab *>(tabs->currentWidget());
        CHECK(opened != nullptr);
        CHECK(opened->sessionPath() == histPath);

        // Runtime language switch retranslates sidebar and open tabs.
        QLineEdit *search = nullptr;
        for (QLineEdit *le : mw.findChildren<QLineEdit *>()) {
            if (le->placeholderText().contains(QStringLiteral("搜索")) ||
                le->placeholderText().contains(QStringLiteral("Search")))
                search = le;
        }
        CHECK(search != nullptr);
        mw.setLanguage(QStringLiteral("en"));
        CHECK(search->placeholderText() == QStringLiteral("Search sessions…"));
        CHECK(mw.windowTitle().contains(QStringLiteral("Paipai AI Assistant")));
        CHECK(tabs->tabText(tabs->currentIndex()) == opened->title());
        mw.setLanguage(QStringLiteral("zh"));
        CHECK(search->placeholderText() == QStringLiteral("搜索会话…"));
        CHECK(mw.windowTitle().contains(QStringLiteral("派派AI助手")));
        // Sidebar: New/Refresh share a row; search and the sort menu button share
        // the next row, above the session list.
        {
            QToolButton *newBtn = mw.findChild<QToolButton *>(QStringLiteral("newSessionButton"));
            QToolButton *refreshBtn = mw.findChild<QToolButton *>(QStringLiteral("refreshSessionsButton"));
            QToolButton *fontBtn = mw.findChild<QToolButton *>(QStringLiteral("fontButton"));
            QToolButton *settingsBtn = mw.findChild<QToolButton *>(QStringLiteral("settingsButton"));
            QToolButton *pluginBtn = mw.findChild<QToolButton *>(QStringLiteral("pluginButton"));
            QToolButton *sortBtn = mw.findChild<QToolButton *>(QStringLiteral("sessionSortButton"));
            QLineEdit *searchEdit = mw.findChild<QLineEdit *>(QStringLiteral("sessionSearchEdit"));
            QListWidget *sessionList = mw.findChild<QListWidget *>();
            CHECK(newBtn != nullptr);
            CHECK(refreshBtn != nullptr);
            CHECK(fontBtn != nullptr);
            CHECK(settingsBtn != nullptr);
            CHECK(pluginBtn != nullptr);
            CHECK(sortBtn != nullptr);
            CHECK(searchEdit != nullptr);
            CHECK(sessionList != nullptr);
            CHECK(!newBtn->icon().isNull());
            CHECK(!refreshBtn->icon().isNull());
            CHECK(!fontBtn->icon().isNull());
            CHECK(!settingsBtn->icon().isNull());
            CHECK(!pluginBtn->icon().isNull());
            CHECK(!sortBtn->icon().isNull());
            CHECK(newBtn->text().isEmpty());
            CHECK(refreshBtn->text().isEmpty());
            CHECK(fontBtn->text().isEmpty());
            CHECK(settingsBtn->text().isEmpty());
            CHECK(pluginBtn->text().isEmpty());
            CHECK(sortBtn->text().isEmpty());
            CHECK(fontBtn->menu() != nullptr);
            CHECK(fontBtn->menu()->actions().size() == 3);
            CHECK(fontBtn->menu()->actions().at(0)->text().contains(QStringLiteral("增大字体")));
            CHECK(fontBtn->menu()->actions().at(1)->text().contains(QStringLiteral("减小字体")));
            CHECK(fontBtn->menu()->actions().at(2)->text().contains(QStringLiteral("重置字体")));
            CHECK(fontBtn->menu()->actions().at(0)->shortcuts().size() >= 2);
            CHECK(fontBtn->menu()->actions().at(1)->shortcuts().size() >= 2);
            CHECK(fontBtn->menu()->actions().at(2)->shortcut() == QKeySequence(QStringLiteral("Ctrl+0")));
            CHECK(sortBtn->menu() != nullptr);
            CHECK(sortBtn->menu()->actions().size() == 3);
            QAction *recentAct = mw.findChild<QAction *>(QStringLiteral("sortRecentAction"));
            QAction *openedAct = mw.findChild<QAction *>(QStringLiteral("sortOpenedAction"));
            QAction *nameAct = mw.findChild<QAction *>(QStringLiteral("sortNameAction"));
            CHECK(recentAct && recentAct->isCheckable());
            CHECK(openedAct && openedAct->isCheckable());
            CHECK(nameAct && nameAct->isCheckable());
            const QRect newRect(newBtn->mapTo(&mw, QPoint(0, 0)), newBtn->size());
            const QRect refreshRect(refreshBtn->mapTo(&mw, QPoint(0, 0)), refreshBtn->size());
            const QRect fontRect(fontBtn->mapTo(&mw, QPoint(0, 0)), fontBtn->size());
            const QRect settingsRect(settingsBtn->mapTo(&mw, QPoint(0, 0)), settingsBtn->size());
            const QRect pluginRect(pluginBtn->mapTo(&mw, QPoint(0, 0)), pluginBtn->size());
            const QRect searchRect(searchEdit->mapTo(&mw, QPoint(0, 0)), searchEdit->size());
            const QRect sortRect(sortBtn->mapTo(&mw, QPoint(0, 0)), sortBtn->size());
            const QRect listRect(sessionList->mapTo(&mw, QPoint(0, 0)), sessionList->size());
            auto sameRow = [](const QRect &a, const QRect &b) {
                return a.top() <= b.bottom() && b.top() <= a.bottom();
            };
            CHECK(sameRow(newRect, refreshRect));
            CHECK(sameRow(newRect, fontRect));
            CHECK(sameRow(newRect, settingsRect));
            CHECK(sameRow(newRect, pluginRect));
            CHECK(sameRow(searchRect, sortRect));
            CHECK(newRect.right() <= refreshRect.left());
            CHECK(refreshRect.right() <= fontRect.left());
            CHECK(fontRect.right() <= settingsRect.left());
            CHECK(settingsRect.right() <= pluginRect.left());
            CHECK(searchRect.right() <= sortRect.left());
            const int rowBottom = qMax(pluginRect.bottom(), qMax(newRect.bottom(), refreshRect.bottom()));
            CHECK(pluginRect.bottom() >= rowBottom);
            CHECK(searchRect.top() >= rowBottom);
            CHECK(sortRect.top() >= rowBottom);
            CHECK(listRect.top() >= qMax(searchRect.bottom(), sortRect.bottom()));

            // No menu bar or status bar remains; transient messages use toasts.
            CHECK(mw.findChild<QMenuBar *>() == nullptr);
            CHECK(mw.findChild<QStatusBar *>() == nullptr);
            CHECK(mw.findChild<ada::ToastCenter *>() != nullptr);

            nameAct->trigger();
            CHECK(nameAct->isChecked());
            ada::AppConfig sortSaved;
            sortSaved.load();
            CHECK(sortSaved.sessionSort == QStringLiteral("name"));
        }

        // Runtime theme switching, icons and persistence.
        CHECK(mw.findChild<QPushButton *>() != nullptr);
        bool hasIconButton = false;
        for (QPushButton *b : mw.findChildren<QPushButton *>()) {
            if (!b->icon().isNull())
                hasIconButton = true;
        }
        CHECK(hasIconButton);
        mw.setTheme(QStringLiteral("dark"));
        CHECK(mw.theme() == QStringLiteral("dark"));
        CHECK(ada::isDarkTheme());
        CHECK(QApplication::palette().color(QPalette::Window) == ada::themeColors().window);
        CHECK(!opened->findChildren<QPushButton *>().isEmpty());
        for (QPushButton *b : opened->findChildren<QPushButton *>()) {
            if (b->text().contains(QStringLiteral("压缩")))
                CHECK(!b->icon().isNull());
        }
        {
            QToolButton *termTool = opened->findChild<QToolButton *>(QStringLiteral("terminalButton"));
            CHECK(termTool != nullptr);
            CHECK(!termTool->icon().isNull());
            CHECK(termTool->toolTip() == QStringLiteral("打开终端") ||
                  termTool->toolTip() == QStringLiteral("Open terminal"));
        }
        mw.setTheme(QStringLiteral("light"));
        CHECK(mw.theme() == QStringLiteral("light"));
        CHECK(!ada::isDarkTheme());
        CHECK(QApplication::palette().color(QPalette::Window) == ada::themeColors().window);

        QSplitter *splitter = mw.findChild<QSplitter *>();
        CHECK(splitter != nullptr);
        splitter->setSizes({300, 700});
        mw.close();
        ada::AppConfig saved;
        saved.load();
        CHECK(!saved.splitterSizes.isEmpty());
        CHECK(saved.splitterSizes.contains(QLatin1Char(',')));
        CHECK(saved.theme == QStringLiteral("light"));
    }

    tab.stop();
    hist.stop();
    // Context usage pre-warning at 80% / 90% of the model window.
    {
        const QByteArray oldTokens = qgetenv("FAKE_PI_CONTEXT_TOKENS");
        const QByteArray oldWindow = qgetenv("FAKE_PI_CONTEXT_WINDOW");
        qputenv("FAKE_PI_CONTEXT_TOKENS", "850000");
        qputenv("FAKE_PI_CONTEXT_WINDOW", "1000000");
        ada::ChatTab warnTab(cfg, dir.filePath(QStringLiteral("sessions/--tmp--/warn.jsonl")));
        warnTab.resize(900, 600);
        warnTab.show();
        warnTab.start();
        CHECK(waitFor([&]() {
            if (!warnTab.isProcessRunning())
                return false;
            for (int i = 0; i < warnTab.chatList()->size(); ++i) {
                auto m = warnTab.chatList()->at(i);
                if (m && m->role == ada::MsgRole::System &&
                    m->text.contains(QStringLiteral("850000")) &&
                    m->text.contains(QStringLiteral("1000000")) &&
                    m->text.contains(QStringLiteral("接近模型上限")))
                    return true;
            }
            return false;
        }, 3000));
        if (oldTokens.isEmpty())
            qunsetenv("FAKE_PI_CONTEXT_TOKENS");
        else
            qputenv("FAKE_PI_CONTEXT_TOKENS", oldTokens);
        if (oldWindow.isEmpty())
            qunsetenv("FAKE_PI_CONTEXT_WINDOW");
        else
            qputenv("FAKE_PI_CONTEXT_WINDOW", oldWindow);
    }

    std::printf("test_chat OK\n");
    return 0;
}
