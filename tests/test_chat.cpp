#include "ui/chat_tab.h"
#include "ui/main_window.h"
#include "ui/virtual_chat_view.h"
#include "core/config.h"
#include "core/session_history.h"
#include "core/util.h"

#include <QApplication>
#include <QListWidget>
#include <QMouseEvent>
#include <QTabWidget>
#include <QElapsedTimer>
#include <QScrollBar>
#include <QThread>
#include <QDir>
#include <QFile>
#include <QTextStream>
#include <QTimer>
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
    QApplication app(argc, argv);
    QTemporaryDir dir;
    CHECK(dir.isValid());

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
    CHECK(waitFor([&]() { return tab.chatList()->size() >= 5 &&
                                 !tab.isAgentRunning(); }));
    {
        bool foundTool = false;
        for (int i = 0; i < tab.chatList()->size(); ++i) {
            auto m = tab.chatList()->at(i);
            if (m && m->role == ada::MsgRole::Tool && m->toolTitle.contains(QStringLiteral("完成")))
                foundTool = true;
        }
        CHECK(foundTool);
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

    // Clicking a session row must open it (regression: double-click/single-click).
    {
        ada::MainWindow mw(cfg);
        mw.show();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QListWidget *list = mw.findChild<QListWidget *>();
        CHECK(list != nullptr);
        CHECK(list->count() > 0);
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
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(pos), Qt::LeftButton,
                          Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(list->viewport(), &press);
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(pos), Qt::LeftButton,
                            Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(list->viewport(), &release);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 100);
        QTabWidget *tabs = mw.findChild<QTabWidget *>();
        CHECK(tabs != nullptr);
        auto *opened = qobject_cast<ada::ChatTab *>(tabs->currentWidget());
        CHECK(opened != nullptr);
        CHECK(opened->sessionPath() == histPath);
        mw.close();
    }

    tab.stop();
    hist.stop();
    std::printf("test_chat OK\n");
    return 0;
}
