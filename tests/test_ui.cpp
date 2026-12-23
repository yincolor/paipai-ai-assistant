#include "core/chat_model.h"
#include "ui/virtual_chat_view.h"

#include <QApplication>
#include <QScrollBar>
#include <QTimer>

#include <cstdio>

#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); return 1; } } while (0)

static void pump(int ms = 100)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);

    ada::ChatList list;
    for (int i = 0; i < 200; ++i) {
        auto m = std::make_shared<ada::ChatMessage>();
        if (i % 5 == 0) {
            m->role = ada::MsgRole::Tool;
            m->toolTitle = QStringLiteral("tool-%1 完成").arg(i);
            m->toolBody = QStringLiteral("line1\nline2\nline3");
        } else if (i % 2 == 0) {
            m->role = ada::MsgRole::User;
            m->text = QStringLiteral("User message %1 with some text").arg(i);
        } else {
            m->role = ada::MsgRole::Assistant;
            m->text = QStringLiteral("# Heading %1\n\nSome **bold** text and `code`.\n\n"
                                     "- item one\n- item two\n\n```\ncode block\n```").arg(i);
            m->thinking = QStringLiteral("thinking %1").arg(i);
        }
        list.append(m);
    }

    ada::VirtualChatView view(&list);
    view.resize(800, 500);
    view.show();
    pump(100);
    view.scrollToBottom();
    pump(200);

    CHECK(list.size() == 200);
    CHECK(view.visibleBubbleCount() > 0);
    CHECK(view.visibleBubbleCount() < 40); // virtualized: only visible + overscan

    QScrollBar *sb = view.verticalScrollBar();
    CHECK(sb->value() == sb->maximum());
    const QRect lastRect = view.rowViewportRect(list.size() - 1);
    CHECK(lastRect.isValid());
    CHECK(lastRect.top() >= 0);
    CHECK(lastRect.bottom() <= view.viewport()->height());
    CHECK(view.isStickBottom());

    // Scroll up, then append a message; must not force scroll back to bottom.
    sb->setValue(0);
    pump(50);
    CHECK(!view.isStickBottom());
    auto extra = std::make_shared<ada::ChatMessage>();
    extra->role = ada::MsgRole::User;
    extra->text = QStringLiteral("extra");
    list.append(extra);
    pump(50);
    CHECK(!view.isStickBottom());

    // Scroll back down: last row must be fully visible again.
    view.scrollToBottom();
    pump(150);
    const QRect extraRect = view.rowViewportRect(list.size() - 1);
    CHECK(extraRect.isValid());
    CHECK(extraRect.bottom() <= view.viewport()->height());
    CHECK(sb->value() == sb->maximum());

    // Rapid resize should stay responsive and settle with last row fully visible.
    for (int i = 0; i < 12; ++i) {
        view.resize((i % 2 == 0) ? 640 : 900, 520);
        pump(8);
    }
    view.resize(820, 520);
    pump(220);
    const QRect settledRect = view.rowViewportRect(list.size() - 1);
    CHECK(settledRect.isValid());
    CHECK(settledRect.bottom() <= view.viewport()->height());
    CHECK(sb->value() == sb->maximum());

    std::printf("test_ui OK virtualized=%d/%d\n", view.visibleBubbleCount(), list.size());
    return 0;
}
