#include "core/attachments.h"
#include "core/app_log.h"
#include "core/config.h"
#include "core/pi_locator.h"
#include "core/pi_runtime.h"
#include "core/util.h"
#include "core/i18n.h"
#include "core/chat_model.h"
#include "core/markdown.h"
#include "core/session_history.h"
#include "core/session_store.h"
#include "core/single_instance.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTextStream>
#include <QDir>
#include <QFileInfo>
#include <QElapsedTimer>

#include <cstdio>

#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); return 1; } } while (0)

int main(int argc, char **argv)
{
    QTemporaryDir configRoot;
    CHECK(configRoot.isValid());
    qputenv("XDG_CONFIG_HOME", configRoot.path().toUtf8());
    QCoreApplication app(argc, argv);
    ada::i18nSetLanguage(QStringLiteral("zh"));

    // i18n switching + --lang argument parsing
    CHECK(ada::i18nSetLanguage(QStringLiteral("en")));
    CHECK(ada::T("发送", "Send") == QStringLiteral("Send"));
    CHECK(!ada::i18nSetLanguage(QStringLiteral("fr")));
    CHECK(ada::i18nSetLanguage(QStringLiteral("zh_CN")));
    CHECK(ada::T("发送", "Send") == QStringLiteral("发送"));
    {
        char arg0[] = "app";
        char arg1[] = "--lang";
        char arg2[] = "en";
        char arg3[] = "--foo";
        char *argvStore[] = {arg0, arg1, arg2, arg3, nullptr};
        char **argvPtr = argvStore;
        int argc2 = 4;
        ada::i18nInit(argc2, argvPtr);
        CHECK(argc2 == 2);
        CHECK(QString::fromLatin1(argvPtr[1]) == QStringLiteral("--foo"));
        CHECK(ada::i18nForcedByCli());
        CHECK(ada::i18nLanguage() == ada::UiLanguage::En);
        ada::i18nSetLanguage(QStringLiteral("zh"));
    }

    // Config compatibility: legacy [general]/[General] root keys and
    // Qt's [%General] group are both read; stale session_dir falls back.
    {
        const QString cfgPath = ada::AppConfig::configPath();
        CHECK(cfgPath.startsWith(configRoot.path()));
        QDir().mkpath(QFileInfo(cfgPath).absolutePath());
        {
            QFile f(cfgPath);
            CHECK(f.open(QIODevice::WriteOnly | QIODevice::Text));
            QTextStream out(&f);
            out << "[general]\n"
                << "font_size=15\n"
                << "window_width=1000\n"
                << "window_height=700\n"
                << "pi_command=pi-legacy\n"
                << "cwd=/tmp/legacy-cwd\n"
                << "language=en\n"
                << "\n[session]\n"
                << "model_provider=prov\n"
                << "model_id=mod\n"
                << "thinking_level=low\n"
                << "last_session_file=/tmp/last.jsonl\n"
                << "session_dir=/tmp/ada-stale-nonexistent-session-dir\n";
        }
        ada::AppConfig c;
        c.load();
        CHECK(c.fontSize == 15);
        CHECK(c.windowWidth == 1000);
        CHECK(c.windowHeight == 700);
        CHECK(c.piCommand == QStringLiteral("pi-legacy"));
        CHECK(c.cwd == QStringLiteral("/tmp/legacy-cwd"));
        CHECK(c.language == QStringLiteral("en"));
        CHECK(c.modelProvider == QStringLiteral("prov"));
        CHECK(c.modelId == QStringLiteral("mod"));
        CHECK(c.thinkingLevel == QStringLiteral("low"));
        CHECK(c.lastSessionFile == QStringLiteral("/tmp/last.jsonl"));
        CHECK(c.sessionDir == QStringLiteral("/tmp/ada-stale-nonexistent-session-dir"));

        qunsetenv("PI_CODING_AGENT_SESSION_DIR");
        const QString defaultDir = QDir(QDir::homePath()).filePath(QStringLiteral(".pi/agent/sessions"));
        if (QDir(defaultDir).exists())
            CHECK(c.effectiveSessionDir() == defaultDir);

        c.sessionDir = configRoot.path();
        CHECK(c.effectiveSessionDir() == configRoot.path());
        qputenv("PI_CODING_AGENT_SESSION_DIR", configRoot.path().toUtf8());
        CHECK(c.effectiveSessionDir() == configRoot.path());
        qunsetenv("PI_CODING_AGENT_SESSION_DIR");

        // Save writes canonical Qt group and round-trips.
        c.language = QStringLiteral("zh");
        c.fontSize = 14;
        c.splitterSizes = QStringLiteral("300,700");
        c.sessionSort = QStringLiteral("name");
        c.pinnedSessions = QStringList{QStringLiteral("/tmp/pin1.jsonl"),
                                       QStringLiteral("/tmp/pin2.jsonl")};
        c.recentSessionFiles = QStringList{QStringLiteral("/tmp/recent.jsonl")};
        c.theme = QStringLiteral("dark");
        c.setSessionFoldMode(QStringLiteral("/tmp/sess.jsonl"), QStringLiteral("collapsed"));
        c.setSessionFoldMode(QStringLiteral("/tmp/other.jsonl"), QStringLiteral("errors"));
        CHECK(c.save());
        ada::AppConfig reloaded;
        reloaded.load();
        CHECK(reloaded.language == QStringLiteral("zh"));
        CHECK(reloaded.fontSize == 14);
        CHECK(reloaded.sessionDir == configRoot.path());
        CHECK(reloaded.splitterSizes == QStringLiteral("300,700"));
        CHECK(reloaded.sessionSort == QStringLiteral("name"));
        CHECK(reloaded.pinnedSessions == c.pinnedSessions);
        CHECK(reloaded.recentSessionFiles == c.recentSessionFiles);
        CHECK(reloaded.theme == QStringLiteral("dark"));
        CHECK(reloaded.sessionFoldMode(QStringLiteral("/tmp/sess.jsonl")) == QStringLiteral("collapsed"));
        CHECK(reloaded.sessionFoldMode(QStringLiteral("/tmp/other.jsonl")) == QStringLiteral("errors"));
        CHECK(reloaded.sessionFoldMode(QStringLiteral("/tmp/unknown.jsonl")) == QStringLiteral("errors"));
        reloaded.removeSessionFoldMode(QStringLiteral("/tmp/sess.jsonl"));
        CHECK(reloaded.sessionFoldMode(QStringLiteral("/tmp/sess.jsonl")) == QStringLiteral("errors"));
        CHECK(reloaded.sessionFoldMode(QStringLiteral("/tmp/other.jsonl")) == QStringLiteral("errors"));
        CHECK(reloaded.sessionFoldPrefs.size() == 1);
        CHECK(QDir(QFileInfo(cfgPath).absolutePath())
                  .entryList(QStringList{QStringLiteral("*.tmp*")}, QDir::Files)
                  .isEmpty());
        QFile rf(cfgPath);
        CHECK(rf.open(QIODevice::ReadOnly));
        const QString savedText = QString::fromUtf8(rf.readAll());
        CHECK(!savedText.contains(QStringLiteral("[General]")));
        CHECK(savedText.contains(QStringLiteral("[%General]")));
    }

    // File logger honors ADA_LOG_FILE and writes timestamped levels.
    {
        QTemporaryDir logDir;
        CHECK(logDir.isValid());
        const QString logPath = logDir.filePath(QStringLiteral("app.log"));
        const QByteArray oldLog = qgetenv("ADA_LOG_FILE");
        qputenv("ADA_LOG_FILE", logPath.toUtf8());
        CHECK(ada::appLogPath() == QDir::cleanPath(logPath));
        ada::logInfo(QStringLiteral("log-test-info"));
        ada::logError(QStringLiteral("log-test-error"));
        QFile lf(logPath);
        CHECK(lf.open(QIODevice::ReadOnly));
        const QByteArray logged = lf.readAll();
        lf.close();
        CHECK(logged.contains("log-test-info"));
        CHECK(logged.contains("[INFO]"));
        CHECK(logged.contains("log-test-error"));
        CHECK(logged.contains("[ERROR]"));

        // Exceeding 5MB rotates to max-suffix + 1 without renaming old backups.
        for (int n = 1; n <= 6; ++n) {
            QFile big(logPath);
            CHECK(big.open(QIODevice::WriteOnly | QIODevice::Truncate));
            CHECK(big.write(QByteArray(5 * 1024 * 1024 + 1, 'x')) == 5 * 1024 * 1024 + 1);
            big.close();
            ada::logInfo(QStringLiteral("rotate-%1").arg(n));
            if (n == 2) {
                CHECK(QFileInfo(logPath + QStringLiteral(".1")).exists());
                CHECK(QFileInfo(logPath + QStringLiteral(".2")).exists());
                CHECK(!QFileInfo(logPath + QStringLiteral(".3")).exists());
            }
        }
        // Six rotations produce .2 ... .6; oldest .1 is removed to keep five backups.
        CHECK(!QFileInfo(logPath + QStringLiteral(".1")).exists());
        for (int n = 2; n <= 6; ++n)
            CHECK(QFileInfo(logPath + QStringLiteral(".") + QString::number(n)).exists());
        CHECK(!QFileInfo(logPath + QStringLiteral(".7")).exists());
        CHECK(QFileInfo(logPath).size() < 1024);
        if (oldLog.isEmpty())
            qunsetenv("ADA_LOG_FILE");
        else
            qputenv("ADA_LOG_FILE", oldLog);
    }

    // Pi command discovery and validation.
    {
        QTemporaryDir home;
        CHECK(home.isValid());
        const QString binDir = home.filePath(QStringLiteral("bin"));
        const QString hiddenBin = home.filePath(QStringLiteral(".bin"));
        const QString localBin = home.filePath(QStringLiteral(".local/bin"));
        CHECK(QDir().mkpath(binDir));
        CHECK(QDir().mkpath(localBin));
        const QStringList common = ada::piCommonSearchDirs(home.path());
        CHECK(common.size() == 3);
        CHECK(common.at(0) == QDir::cleanPath(binDir));
        CHECK(common.at(1) == QDir::cleanPath(hiddenBin));
        CHECK(common.at(2) == QDir::cleanPath(localBin));

        auto writeScript = [](const QString &path, const QByteArray &body, bool executable) {
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
                return false;
            f.write(body);
            f.close();
            if (!executable)
                return true;
            return f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                    QFileDevice::ExeOwner | QFileDevice::ReadGroup |
                                    QFileDevice::ExeGroup | QFileDevice::ReadOther |
                                    QFileDevice::ExeOther);
        };
        const QString pi1 = QDir(binDir).filePath(QStringLiteral("pi"));
        const QString pi2 = QDir(localBin).filePath(QStringLiteral("pi"));
        CHECK(writeScript(pi1, "#!/bin/sh\necho fake-pi 1.0\n", true));
        CHECK(writeScript(pi2, "#!/bin/sh\necho fake-pi 1.0\n", true));
        const QString bad = QDir(localBin).filePath(QStringLiteral("bad-pi"));
        CHECK(writeScript(bad, "#!/bin/sh\necho bad 1.0 >&2\nexit 3\n", true));
        const QString nonexec = QDir(localBin).filePath(QStringLiteral("nonexec-pi"));
        CHECK(writeScript(nonexec, "#!/bin/sh\necho nope\n", false));

        const QStringList found = ada::piFindCandidatesInDirs(
            QStringLiteral("pi"), {binDir, hiddenBin, binDir, localBin});
        CHECK(found.size() == 2);
        CHECK(found.at(0) == QDir::cleanPath(pi1));
        CHECK(found.at(1) == QDir::cleanPath(pi2));

        QString err;
        CHECK(ada::piValidateCommand(pi1, &err));
        CHECK(err.isEmpty());
        QString resolved;
        CHECK(ada::piResolveConfiguredCommand(pi1, &resolved, &err));
        CHECK(resolved == QDir::cleanPath(pi1));
        CHECK(!ada::piValidateCommand(bad, &err));
        CHECK(!err.isEmpty());
        CHECK(!ada::piValidateCommand(nonexec, &err));
        CHECK(!err.isEmpty());
        CHECK(!ada::piValidateCommand(home.filePath(QStringLiteral("missing-pi")), &err));
        CHECK(!err.isEmpty());
        CHECK(!ada::piResolveConfiguredCommand(QString(), &resolved, &err));
        CHECK(!err.isEmpty());

        const QProcessEnvironment base = QProcessEnvironment::systemEnvironment();
        const QProcessEnvironment env = ada::piEnvironmentForProgram(pi1, base);
        CHECK(env.value(QStringLiteral("PATH")).startsWith(
            QDir::cleanPath(binDir) + QLatin1Char(':')));

        // Interactive shell PATH extraction uses markers and ignores startup noise.
        const QString fakeShell = home.filePath(QStringLiteral("fake-shell"));
        CHECK(writeScript(fakeShell,
                          "#!/bin/sh\nprintf 'welcome\\n__ADA_PI_PATH_BEGIN__/tmp/pi-a:/tmp/pi-b__ADA_PI_PATH_END__\\n'\n",
                          true));
        const QByteArray oldShell = qgetenv("SHELL");
        qputenv("SHELL", fakeShell.toUtf8());
        const QStringList shellDirs = ada::piShellPathDirs(1000);
        if (oldShell.isEmpty())
            qunsetenv("SHELL");
        else
            qputenv("SHELL", oldShell);
        CHECK(shellDirs.size() == 2);
        CHECK(shellDirs.at(0) == QStringLiteral("/tmp/pi-a"));
        CHECK(shellDirs.at(1) == QStringLiteral("/tmp/pi-b"));

        // A pi script with `#!/usr/bin/env <tool>` must find a custom tool
        // (like node) through the interactive shell PATH when the desktop PATH
        // lacks that directory. Validation retries with the shell PATH, and
        // the runtime environment reuses the cached result.
        {
            ada::piClearRuntimeShellPathCache();
            const QString piEnvDir = home.filePath(QStringLiteral("env-pi"));
            const QString nodeDir = home.filePath(QStringLiteral("custom-node/bin"));
            CHECK(QDir().mkpath(piEnvDir));
            CHECK(QDir().mkpath(nodeDir));
            const QString piEnvScript = QDir(piEnvDir).filePath(QStringLiteral("pi-env"));
            const QString fakeNode = QDir(nodeDir).filePath(QStringLiteral("ada-test-node"));
            CHECK(writeScript(fakeNode, "#!/bin/sh\necho fake-node\n", true));
            CHECK(writeScript(piEnvScript, "#!/usr/bin/env ada-test-node\n", true));

            const QString nodeShell = home.filePath(QStringLiteral("node-shell"));
            const QByteArray nodeShellBody =
                "#!/bin/sh\nprintf 'startup noise\\n__ADA_PI_PATH_BEGIN__" +
                QDir::cleanPath(nodeDir).toUtf8() +
                ":/usr/bin:/bin__ADA_PI_PATH_END__\\n'\n";
            CHECK(writeScript(nodeShell, nodeShellBody, true));

            qputenv("SHELL", nodeShell.toUtf8());
            CHECK(ada::piValidateCommand(piEnvScript, &err));
            CHECK(err.isEmpty());
            const QProcessEnvironment envWithShell =
                ada::piEnvironmentForProgram(piEnvScript, base);
            const QStringList envPathDirs =
                envWithShell.value(QStringLiteral("PATH")).split(QLatin1Char(':'));
            CHECK(envPathDirs.size() >= 3);
            CHECK(envPathDirs.first() == QDir::cleanPath(piEnvDir));
            CHECK(envPathDirs.contains(QDir::cleanPath(nodeDir)));

            ada::piClearRuntimeShellPathCache();
            const ada::PiRuntimeCheckResult check = ada::checkPiRuntime(piEnvScript);
            CHECK(check.ok);
            CHECK(check.command == QDir::cleanPath(piEnvScript));
            CHECK(check.error.isEmpty());

            ada::piClearRuntimeShellPathCache();
            if (oldShell.isEmpty())
                qunsetenv("SHELL");
            else
                qputenv("SHELL", oldShell);
        }
    }

    // Terminal/extension text sanitizer strips ANSI/CR and control chars.
    {
        const QString raw = QStringLiteral("\x1b[32mOK\x1b[0m\r\nnext\x1b]0;title\x07" "end\b");
        const QString clean = ada::sanitizeTerminalText(raw);
        CHECK(clean == QStringLiteral("OK\nnextend"));
        CHECK(!clean.contains(QChar(0x1B)));
        CHECK(clean.contains(QStringLiteral("🥗")) == false);
        CHECK(ada::sanitizeTerminalText(QStringLiteral("🥗 ok")).contains(QStringLiteral("🥗")));
    }

    // Markdown
    const QString md = QStringLiteral(
        "# Title\n\nSome **bold** and *italic* and `code` &amp; &lt;tag&gt;\n\n"
        "- one\n- two\n\n```c\nint main(void) { return 0; }\n```\n\n"
        "| A | B |\n|---|---|\n| 1 | 2 |\n\n[link](https://example.com)");
    const QString html = ada::markdownToHtml(md);
    CHECK(html.contains(QStringLiteral("<h1>Title</h1>")));
    CHECK(html.contains(QStringLiteral("<b>bold</b>")));
    CHECK(html.contains(QStringLiteral("<i>italic</i>")));
    CHECK(html.contains(QStringLiteral("<code")));
    CHECK(html.contains(QStringLiteral("&amp;")));
    CHECK(html.contains(QStringLiteral("&lt;tag&gt;")));
    CHECK(html.contains(QStringLiteral("<li>one</li>")));
    CHECK(html.contains(QStringLiteral("<pre")));
    CHECK(html.contains(QStringLiteral("<table")));
    CHECK(html.contains(QStringLiteral("<a href=\"https://example.com\">link</a>")));
    CHECK(ada::markdownToHtml(QString()).isEmpty());

    // Raw HTML is disabled in markdown dialect.
    const QString raw = ada::markdownToHtml(QStringLiteral("<script>alert(1)</script>"));
    CHECK(!raw.contains(QStringLiteral("<script>")));

    // Incremental block markdown: unchanged prefix blocks are reused and only
    // the changed/appended top-level block is re-parsed.
    {
        ada::IncrementalMarkdown inc;
        const QString full = inc.update(md);
        CHECK(full == html);
        const int blocks = inc.blockCount();
        CHECK(blocks >= 4);
        CHECK(inc.lastParsedBlockCount() == blocks);
        CHECK(inc.lastReusedBlockCount() == 0);

        const QString md2 = md + QStringLiteral("\n\nTail **one**");
        CHECK(inc.update(md2) == ada::markdownToHtml(md2));
        CHECK(inc.lastReusedBlockCount() == blocks);
        CHECK(inc.lastParsedBlockCount() == 1);

        const QString md3 = md + QStringLiteral("\n\nTail **one** changed");
        CHECK(inc.update(md3) == ada::markdownToHtml(md3));
        CHECK(inc.lastReusedBlockCount() == blocks);
        CHECK(inc.lastParsedBlockCount() == 1);

        const QString md4 = md3 + QStringLiteral("\n\n- new list\n- item");
        CHECK(inc.update(md4) == ada::markdownToHtml(md4));
        CHECK(inc.lastReusedBlockCount() == inc.blockCount() - 1);
        CHECK(inc.lastParsedBlockCount() == 1);

        // Unchanged update reuses everything and parses nothing.
        CHECK(inc.update(md4) == ada::markdownToHtml(md4));
        CHECK(inc.lastParsedBlockCount() == 0);
        CHECK(inc.lastReusedBlockCount() == inc.blockCount());

        // Loose ordered list must stay one block so numbering is preserved.
        const QString listMd = QStringLiteral("1. one\n\n2. two");
        ada::IncrementalMarkdown listInc;
        CHECK(listInc.update(listMd) == ada::markdownToHtml(listMd));
        CHECK(listInc.blockCount() == 1);

        // Blank lines inside fenced code must not split the code block.
        const QString codeMd = QStringLiteral("```c\nint a;\n\nint b;\n```");
        ada::IncrementalMarkdown codeInc;
        CHECK(codeInc.update(codeMd) == ada::markdownToHtml(codeMd));
        CHECK(codeInc.blockCount() == 1);

        inc.reset();
        CHECK(inc.blockCount() == 0);
        CHECK(inc.update(QString()) == QString());
    }

    // Session store + history cursor + active branch walk.
    QTemporaryDir dir;
    CHECK(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("--tmp--/sess.jsonl"));
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    CHECK(f.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&f);
    out << "{\"type\":\"session\",\"version\":3,\"id\":\"sess-1\",\"cwd\":\"/tmp\"}\n";
    out << "{\"type\":\"model_change\",\"id\":\"m1\",\"parentId\":null,\"modelId\":\"test-model\"}\n";
    out << "{\"type\":\"message\",\"id\":\"u1\",\"parentId\":\"m1\",\"message\":{\"role\":\"user\",\"content\":\"Hello **world**\"}}\n";
    out << "{\"type\":\"message\",\"id\":\"a1\",\"parentId\":\"u1\",\"message\":{\"role\":\"assistant\",\"content\":[{\"type\":\"thinking\",\"thinking\":\"hmm\"},{\"type\":\"text\",\"text\":\"Answer\"},{\"type\":\"toolCall\",\"id\":\"t1\",\"name\":\"bash\",\"arguments\":{\"command\":\"ls\"}}]}}\n";
    out << "{\"type\":\"message\",\"id\":\"tr1\",\"parentId\":\"a1\",\"message\":{\"role\":\"toolResult\",\"toolCallId\":\"t1\",\"toolName\":\"bash\",\"isError\":false,\"durationMs\":12,\"content\":[{\"type\":\"text\",\"text\":\"file.txt\"}]}}\n";
    f.close();

    ada::SessionInfo info;
    CHECK(ada::SessionStore::parseFile(path, &info));
    CHECK(info.id == QStringLiteral("sess-1"));
    CHECK(info.cwd == QStringLiteral("/tmp"));
    CHECK(info.model == QStringLiteral("test-model"));
    CHECK(info.preview == QStringLiteral("Hello **world**"));

    ada::HistoryCursor cursor(path);
    CHECK(cursor.isValid());
    auto items = cursor.load(30);
    CHECK(items.size() == 4);
    CHECK(items[0]->kind == ada::HistoryKind::User);
    CHECK(items[0]->text == QStringLiteral("Hello **world**"));
    CHECK(items[1]->kind == ada::HistoryKind::Assistant);
    CHECK(items[1]->text == QStringLiteral("Answer"));
    CHECK(items[1]->thinking == QStringLiteral("hmm"));
    CHECK(items[2]->kind == ada::HistoryKind::Tool);
    CHECK(items[2]->toolPhase == ada::ToolPhase::Run);
    CHECK(items[2]->toolTitle == QStringLiteral("bash"));
    CHECK(items[2]->toolCallId == QStringLiteral("t1"));
    CHECK(items[2]->toolBody == QStringLiteral("ls"));
    CHECK(items[3]->kind == ada::HistoryKind::Tool);
    CHECK(items[3]->toolPhase == ada::ToolPhase::Result);
    CHECK(items[3]->toolTitle == QStringLiteral("bash"));
    CHECK(items[3]->toolCallId == QStringLiteral("t1"));
    CHECK(items[3]->toolDurationMs == 12);
    CHECK(items[3]->toolBody == QStringLiteral("file.txt"));
    CHECK(cursor.atEof());

    // Lazy history load: metadata + lengths only, bodies hydrated on demand by entry offset.
    {
        ada::HistoryCursor lazyCursor(path);
        CHECK(lazyCursor.isValid());
        const auto lazyItems = lazyCursor.load(30, true);
        CHECK(lazyItems.size() == 4);
        CHECK(lazyItems[0]->lazy);
        CHECK(lazyItems[0]->text.isEmpty());
        CHECK(lazyItems[0]->textLength == QStringLiteral("Hello **world**").size());
        CHECK(lazyItems[1]->lazy);
        CHECK(lazyItems[1]->text.isEmpty());
        CHECK(lazyItems[1]->thinking.isEmpty());
        CHECK(lazyItems[1]->textLength == QStringLiteral("Answer").size());
        CHECK(lazyItems[1]->thinkingLength == QStringLiteral("hmm").size());
        CHECK(lazyItems[2]->lazy);
        CHECK(lazyItems[2]->toolCallId == QStringLiteral("t1"));
        CHECK(lazyItems[2]->toolBody.isEmpty());
        CHECK(lazyItems[2]->toolBodyLength == QStringLiteral("ls").size());
        CHECK(lazyItems[2]->entryOffset >= 0);
        CHECK(lazyItems[2]->subIndex >= 0);
        CHECK(lazyItems[3]->lazy);
        CHECK(lazyItems[3]->toolCallId == QStringLiteral("t1"));
        CHECK(lazyItems[3]->toolDurationMs == 12);
        CHECK(lazyItems[3]->toolBody.isEmpty());
        CHECK(lazyItems[3]->toolBodyLength == QStringLiteral("file.txt").size());

        auto userMsg = std::make_shared<ada::ChatMessage>();
        userMsg->role = ada::MsgRole::User;
        userMsg->textLength = lazyItems[0]->textLength;
        userMsg->lazyText = {path, lazyItems[0]->entryOffset, lazyItems[0]->entryId,
                             lazyItems[0]->subIndex, true};
        ada::hydrateMessageText(userMsg);
        CHECK(userMsg->text == QStringLiteral("Hello **world**"));
        CHECK(!userMsg->lazyText.pending);

        auto assistantMsg = std::make_shared<ada::ChatMessage>();
        assistantMsg->role = ada::MsgRole::Assistant;
        assistantMsg->lazyText = {path, lazyItems[1]->entryOffset, lazyItems[1]->entryId,
                                  lazyItems[1]->subIndex, true};
        assistantMsg->lazyThinking = assistantMsg->lazyText;
        ada::hydrateMessageText(assistantMsg);
        CHECK(assistantMsg->text == QStringLiteral("Answer"));
        CHECK(assistantMsg->thinking.isEmpty());
        CHECK(assistantMsg->lazyThinking.pending);
        ada::hydrateMessageThinking(assistantMsg);
        CHECK(assistantMsg->thinking == QStringLiteral("hmm"));
        ada::releaseLazyThinking(assistantMsg);
        CHECK(assistantMsg->thinking.isEmpty());
        CHECK(assistantMsg->lazyThinking.pending);

        auto callMsg = std::make_shared<ada::ChatMessage>();
        callMsg->role = ada::MsgRole::Tool;
        callMsg->toolHasCall = true;
        callMsg->toolCallLength = lazyItems[2]->toolBodyLength;
        callMsg->lazyToolCall = {path, lazyItems[2]->entryOffset, lazyItems[2]->entryId,
                                 lazyItems[2]->subIndex, true};
        ada::hydrateToolCall(callMsg);
        CHECK(callMsg->toolCallBody == QStringLiteral("ls"));
        ada::releaseLazyTool(callMsg);
        CHECK(callMsg->toolCallBody.isEmpty());
        CHECK(callMsg->lazyToolCall.pending);

        auto resultMsg = std::make_shared<ada::ChatMessage>();
        resultMsg->role = ada::MsgRole::Tool;
        resultMsg->toolHasResult = true;
        resultMsg->toolResultLength = lazyItems[3]->toolBodyLength;
        resultMsg->lazyToolResult = {path, lazyItems[3]->entryOffset, lazyItems[3]->entryId,
                                     lazyItems[3]->subIndex, true};
        ada::hydrateToolResult(resultMsg);
        CHECK(resultMsg->toolResultBody == QStringLiteral("file.txt"));
    }

    // Session branches: leaves selectable via parentId, active = last entry.
    {
        const QString branchPath = dir.filePath(QStringLiteral("--tmp--/branches.jsonl"));
        QFile bf(branchPath);
        CHECK(bf.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream bout(&bf);
        bout << "{\"type\":\"session\",\"version\":3,\"id\":\"branch-sess\",\"cwd\":\"/tmp\"}\n";
        bout << "{\"type\":\"message\",\"id\":\"u1\",\"parentId\":null,\"message\":{\"role\":\"user\",\"content\":\"root question\"}}\n";
        bout << "{\"type\":\"message\",\"id\":\"a1\",\"parentId\":\"u1\",\"message\":{\"role\":\"assistant\",\"content\":[{\"type\":\"text\",\"text\":\"root answer\"}]}}\n";
        bout << "{\"type\":\"message\",\"id\":\"u2a\",\"parentId\":\"a1\",\"message\":{\"role\":\"user\",\"content\":\"branch A question\"}}\n";
        bout << "{\"type\":\"message\",\"id\":\"a2a\",\"parentId\":\"u2a\",\"message\":{\"role\":\"assistant\",\"content\":[{\"type\":\"text\",\"text\":\"branch A answer\"}]}}\n";
        bout << "{\"type\":\"message\",\"id\":\"u2b\",\"parentId\":\"a1\",\"message\":{\"role\":\"user\",\"content\":\"branch B question\"}}\n";
        bout << "{\"type\":\"message\",\"id\":\"a2b\",\"parentId\":\"u2b\",\"message\":{\"role\":\"assistant\",\"content\":[{\"type\":\"text\",\"text\":\"branch B answer\"}]}}\n";
        bf.close();
        CHECK(ada::SessionHistory::activeLeafId(branchPath) == QStringLiteral("a2b"));
        const auto branches = ada::SessionHistory::branches(branchPath);
        CHECK(branches.size() == 2);
        int activeCount = 0;
        for (const auto &b : branches) {
            if (b.active) {
                ++activeCount;
                CHECK(b.leafId == QStringLiteral("a2b"));
                CHECK(b.preview == QStringLiteral("branch B question"));
            }
        }
        CHECK(activeCount == 1);
        const auto itemsA = ada::SessionHistory::branchItems(branchPath, QStringLiteral("a2a"));
        bool sawA = false;
        bool sawB = false;
        for (const auto &it : itemsA) {
            if (it && it->text.contains(QStringLiteral("branch A answer")))
                sawA = true;
            if (it && it->text.contains(QStringLiteral("branch B")))
                sawB = true;
        }
        CHECK(sawA);
        CHECK(!sawB);
    }

    // Session metadata cache invalidation, scan refresh, and edge-case lines.
    {
        ada::SessionStore::clearCache();
        QTemporaryDir cacheRoot;
        CHECK(cacheRoot.isValid());
        const QString cachePath = cacheRoot.filePath(QStringLiteral("--tmp--/cache.jsonl"));
        CHECK(QDir().mkpath(QFileInfo(cachePath).absolutePath()));
        {
            QFile cf(cachePath);
            CHECK(cf.open(QIODevice::WriteOnly));
            cf.write("{\"type\":\"session\",\"id\":\"cache-1\",\"cwd\":\"/tmp\"}\n"
                     "{\"type\":\"message\",\"id\":\"u1\",\"message\":{\"role\":\"user\",\"content\":\"first\"}}\n");
        }
        ada::SessionInfo cached;
        CHECK(ada::SessionStore::parseFileCached(cachePath, &cached));
        CHECK(cached.id == QStringLiteral("cache-1"));
        CHECK(cached.preview == QStringLiteral("first"));
        {
            QFile cf(cachePath);
            CHECK(cf.open(QIODevice::Append));
            cf.write("{\"type\":\"session_info\",\"name\":\"updated\"}\n");
        }
        ada::SessionInfo updated;
        CHECK(ada::SessionStore::parseFileCached(cachePath, &updated));
        CHECK(updated.name == QStringLiteral("updated"));

        auto scanned = ada::SessionStore::scan(cacheRoot.path());
        CHECK(scanned.size() == 1);
        CHECK(scanned.at(0).name == QStringLiteral("updated"));
        ada::SessionInfo removeInfo;
        removeInfo.path = cachePath;
        CHECK(ada::SessionStore::remove(removeInfo));
        ada::SessionInfo gone;
        CHECK(!ada::SessionStore::parseFileCached(cachePath, &gone));
        CHECK(ada::SessionStore::scan(cacheRoot.path()).isEmpty());

        const QString edgePath = cacheRoot.filePath(QStringLiteral("--tmp--/edge.jsonl"));
        {
            QFile ef(edgePath);
            CHECK(ef.open(QIODevice::WriteOnly));
            QByteArray edgeData;
            edgeData += "{\"type\":\"session\",\"id\":\"edge-1\",\"cwd\":\"/tmp/edge\"}\r\n";
            edgeData += "not-json\r\n";
            edgeData += "{\"type\":\"message\",\"id\":\"u1\",\"message\":{\"role\":\"user\",\"content\":[{\"type\":\"image\"},{\"type\":\"text\",\"text\":\"  Hello\\n\\t世界  \"}]}}\r\n";
            edgeData += "{\"type\":\"session_info\",\"id\":\"s1\",\"name\":\"名称\"}\r\n";
            edgeData += "{\"type\":\"session_info\",\"id\":\"s2\",\"name\":\"\"}\r\n";
            edgeData += "{\"type\":\"message\",\"id\":\"a1\",\"message\":{\"role\":\"assistant\",\"content\":[]}}\r\n";
            edgeData += "{\"type\":\"model_change\",\"id\":\"m1\",\"modelId\":\"m2\"}";
            CHECK(ef.write(edgeData) == edgeData.size());
        }
        ada::SessionInfo edge;
        CHECK(ada::SessionStore::parseFile(edgePath, &edge));
        CHECK(edge.id == QStringLiteral("edge-1"));
        CHECK(edge.cwd == QStringLiteral("/tmp/edge"));
        CHECK(edge.name == QStringLiteral("名称"));
        CHECK(edge.model == QStringLiteral("m2"));
        CHECK(edge.messageCount == 2);
        CHECK(edge.preview == QStringLiteral("[图片] Hello 世界"));

        const QString noSession = cacheRoot.filePath(QStringLiteral("--tmp--/nosession.jsonl"));
        {
            QFile nf(noSession);
            CHECK(nf.open(QIODevice::WriteOnly));
            nf.write("{\"type\":\"message\",\"message\":{\"role\":\"user\",\"content\":\"hi\"}}\n");
        }
        ada::SessionInfo dummy;
        CHECK(!ada::SessionStore::parseFile(noSession, &dummy));

        // A line spanning the 4MB chunk boundary must still parse as one line.
        const QString bigPath = cacheRoot.filePath(QStringLiteral("--tmp--/big.jsonl"));
        {
            QFile bf(bigPath);
            CHECK(bf.open(QIODevice::WriteOnly));
            QByteArray data;
            data += "{\"type\":\"session\",\"id\":\"big-1\",\"cwd\":\"/tmp\"}\n";
            data += "{\"type\":\"message\",\"id\":\"u1\",\"message\":{\"role\":\"user\",\"content\":\"";
            data += QByteArray(4 * 1024 * 1024 + 64, 'a');
            data += "\"}}\n";
            CHECK(bf.write(data) == data.size());
        }
        ada::SessionInfo big;
        CHECK(ada::SessionStore::parseFile(bigPath, &big));
        CHECK(big.id == QStringLiteral("big-1"));
        CHECK(big.messageCount == 1);
        CHECK(big.preview.size() == 121);
        CHECK(big.preview.startsWith(QStringLiteral("aaa")));
        CHECK(big.preview.endsWith(QStringLiteral("…")));
        ada::SessionStore::clearCache();
    }

    // ChatList mutations
    ada::ChatList list;
    auto m1 = std::make_shared<ada::ChatMessage>();
    m1->role = ada::MsgRole::User;
    m1->text = QStringLiteral("one");
    list.append(m1);
    QVector<ada::ChatMessagePtr> pre;
    auto m0 = std::make_shared<ada::ChatMessage>();
    m0->role = ada::MsgRole::User;
    m0->text = QStringLiteral("zero");
    pre.push_back(m0);
    list.prepend(pre);
    CHECK(list.size() == 2);
    CHECK(list.at(0)->text == QStringLiteral("zero"));
    CHECK(list.at(1)->text == QStringLiteral("one"));
    CHECK(list.remove(m1));
    CHECK(list.size() == 1);

    // Attachments: valid tiny PNG accepted, non-image rejected.
    const QString pngPath = dir.filePath(QStringLiteral("dot.png"));
    QFile png(pngPath);
    CHECK(png.open(QIODevice::WriteOnly));
    const QByteArray pngData = QByteArray::fromBase64(
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAusB9Wl2nGQAAAAASUVORK5CYII=");
    CHECK(png.write(pngData) == pngData.size());
    png.close();
    ada::Attachment att;
    QString attErr;
    CHECK(ada::Attachments::load(pngPath, &att, &attErr));
    CHECK(att.mime == QStringLiteral("image/png"));
    CHECK(att.bytes == pngData.size());
    CHECK(att.base64 == pngData.toBase64());
    const QString txtPath = dir.filePath(QStringLiteral("note.txt"));
    QFile txt(txtPath);
    CHECK(txt.open(QIODevice::WriteOnly));
    txt.write("not an image");
    txt.close();
    CHECK(!ada::Attachments::load(txtPath, &att, &attErr));
    CHECK(!attErr.isEmpty());

    // Single-instance lock, activation forwarding, and release on exit.
    {
        QTemporaryDir runDir;
        CHECK(runDir.isValid());
        const QString lockPath = runDir.filePath(QStringLiteral("instance.lock"));
        const QString serverName = QStringLiteral("ada-test-single-%1")
                                       .arg(QCoreApplication::applicationPid());
        bool releasedLockReacquired = false;
        {
            ada::SingleInstance first(lockPath, serverName);
            CHECK(first.tryAcquire());
            ada::SingleInstance second(lockPath, serverName);
            CHECK(!second.tryAcquire());

            // An activation request received before a receiver is connected
            // is kept pending for the startup path to consume later.
            CHECK(second.notifyPrimary(500, 2));
            bool pending = false;
            QElapsedTimer timer;
            timer.start();
            while (timer.elapsed() < 2000) {
                if (first.takeActivationPending()) {
                    pending = true;
                    break;
                }
                QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            }
            CHECK(pending);

            bool activated = false;
            QObject::connect(&first, &ada::SingleInstance::activationRequested, &first,
                             [&first, &activated]() {
                                 activated = true;
                                 first.takeActivationPending();
                             });
            CHECK(second.notifyPrimary(500, 2));
            timer.restart();
            while (!activated && timer.elapsed() < 2000)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            CHECK(activated);
            CHECK(!first.takeActivationPending());
        }
        {
            ada::SingleInstance third(lockPath, serverName);
            releasedLockReacquired = third.tryAcquire();
        }
        CHECK(releasedLockReacquired);
    }

    std::printf("test_core OK\n");
    return 0;
}
