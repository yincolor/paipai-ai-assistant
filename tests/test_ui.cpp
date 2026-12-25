#include "core/chat_model.h"
#include "core/i18n.h"
#include "ui/message_bubble.h"
#include "ui/virtual_chat_view.h"
#include "ui/theme.h"
#include "ui/pi_setup_dialog.h"
#include "ui/toast.h"

#include <QApplication>
#include <QCoreApplication>
#include <QEnterEvent>
#include <QEventLoop>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QMenu>
#include <QImage>
#include <QLabel>
#include <QScrollBar>
#include <QPushButton>
#include <QRadioButton>
#include <QToolButton>
#include <QFile>
#include <QFontDatabase>
#include <QFontInfo>
#include <QLabel>
#include <QTemporaryDir>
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
    ada::i18nSetLanguage(QStringLiteral("zh"));
    CHECK(!ada::applyTheme(QStringLiteral("light")));
    CHECK(!ada::isDarkTheme());
    CHECK(ada::themeColors().userBar == QColor(0x16, 0xa3, 0x4a));
    CHECK(ada::themeColors().userBg == QColor(0xe8, 0xf7, 0xec));
    CHECK(ada::themeColors().errorColor == QColor(0xdc, 0x26, 0x26));
    {
        const QStringList iconNames = {
            QStringLiteral("add"), QStringLiteral("chat"), QStringLiteral("chevrons-down"),
            QStringLiteral("chevrons-left"), QStringLiteral("chevrons-right"),
            QStringLiteral("chevrons-up"), QStringLiteral("close"), QStringLiteral("compact"),
            QStringLiteral("copy"), QStringLiteral("delete"), QStringLiteral("edit"),
            QStringLiteral("error"), QStringLiteral("file"), QStringLiteral("folder"),
            QStringLiteral("font"), QStringLiteral("image"), QStringLiteral("info"),
            QStringLiteral("new-session"),
            QStringLiteral("paste"), QStringLiteral("plugin"), QStringLiteral("refresh"),
            QStringLiteral("restart"), QStringLiteral("search"), QStringLiteral("send"),
            QStringLiteral("settings"), QStringLiteral("sort"), QStringLiteral("statistics"),
            QStringLiteral("stop"),
            QStringLiteral("terminal"), QStringLiteral("thinking"), QStringLiteral("tool"),
            QStringLiteral("warning")};
        auto checkIconRenders = [](const QIcon &icon) {
            if (icon.isNull())
                return false;
            const QPixmap pm = icon.pixmap(QSize(18, 18));
            if (pm.isNull() || pm.width() <= 0 || pm.height() <= 0)
                return false;
            const QImage img = pm.toImage().convertToFormat(QImage::Format_ARGB32);
            for (int y = 0; y < img.height(); ++y) {
                const QRgb *line = reinterpret_cast<const QRgb *>(img.constScanLine(y));
                for (int x = 0; x < img.width(); ++x) {
                    if (qAlpha(line[x]) > 0)
                        return true;
                }
            }
            return false;
        };
        for (const QString &name : iconNames)
            CHECK(checkIconRenders(ada::themeIcon(name)));
        CHECK(ada::applyTheme(QStringLiteral("dark")));
        CHECK(ada::isDarkTheme());
        CHECK(ada::themeColors().userBar == QColor(0x34, 0xd3, 0x99));
        CHECK(ada::themeColors().userBg == QColor(0x14, 0x3a, 0x27));
        for (const QString &name : iconNames)
            CHECK(checkIconRenders(ada::themeIcon(name)));
        CHECK(!ada::applyTheme(QStringLiteral("light")));
        CHECK(!ada::isDarkTheme());
    }

    // Centralized app font: system family first, installed CJK fallbacks,
    // point-size clamping, and zoom preserves the family list.
    {
        const QFont originalFont = QApplication::font();
        const QString systemFamily =
            QFontInfo(QFontDatabase::systemFont(QFontDatabase::GeneralFont)).family();
        const QFont font = ada::makeAppFont(16);
        CHECK(font.pointSize() == 16);
        CHECK(!font.families().isEmpty());
        if (!systemFamily.isEmpty())
            CHECK(font.families().first() == systemFamily);
        CHECK(ada::makeAppFont(99).pointSize() == 32);
        CHECK(ada::makeAppFont(1).pointSize() == 8);
        ada::applyAppFont(14);
        const QStringList familiesBefore = QApplication::font().families();
        CHECK(QApplication::font().pointSize() == 14);
        ada::applyAppFont(18);
        CHECK(QApplication::font().families() == familiesBefore);
        CHECK(QApplication::font().pointSize() == 18);
        QApplication::setFont(originalFont);
    }

    // Toast notifications: top-right stack, timeout, hover pause/resume,
    // close button, queue limit, and narrow-window clamping.
    {
        QWidget host;
        host.resize(800, 600);
        host.show();
        pump(30);
        ada::ToastCenter center(&host);
        center.setMaxVisible(3);
        center.post(ada::ToastLevel::Info, QStringLiteral("first"), 5000);
        center.post(ada::ToastLevel::Warning, QStringLiteral("second"), 5000);
        CHECK(center.toasts().size() == 2);
        const QList<ada::ToastWidget *> list = center.toasts();
        const QRect firstRect(list[0]->mapTo(&host, QPoint(0, 0)), list[0]->size());
        const QRect secondRect(list[1]->mapTo(&host, QPoint(0, 0)), list[1]->size());
        CHECK(secondRect.top() == 16);
        CHECK(secondRect.right() <= host.width() - 16);
        CHECK(firstRect.top() >= secondRect.bottom() + 8);
        CHECK(firstRect.right() == secondRect.right());
        CHECK(list[0]->property("toastLevel").toString() == QStringLiteral("info"));
        CHECK(list[1]->property("toastLevel").toString() == QStringLiteral("warning"));

        QToolButton *closeBtn = list[0]->findChild<QToolButton *>(QStringLiteral("toastCloseButton"));
        CHECK(closeBtn != nullptr);
        closeBtn->click();
        pump(30);
        CHECK(center.toasts().size() == 1);

        center.post(ada::ToastLevel::Error, QStringLiteral("expires"), 80);
        pump(220);
        CHECK(center.toasts().size() == 1);

        center.post(ada::ToastLevel::Info, QStringLiteral("hover"), 120);
        pump(10);
        CHECK(center.toasts().size() == 2);
        ada::ToastWidget *hoverToast = center.toasts().last();
        CHECK(hoverToast != nullptr);
        {
            const QPointF pos(5, 5);
            QEnterEvent enter(pos, pos, pos);
            QCoreApplication::sendEvent(hoverToast, &enter);
        }
        pump(250);
        CHECK(center.toasts().contains(hoverToast));
        {
            QEvent leave(QEvent::Leave);
            QCoreApplication::sendEvent(hoverToast, &leave);
        }
        pump(250);
        CHECK(!center.toasts().contains(hoverToast));

        center.post(ada::ToastLevel::Info, QStringLiteral("a"), 5000);
        center.post(ada::ToastLevel::Info, QStringLiteral("b"), 5000);
        center.post(ada::ToastLevel::Info, QStringLiteral("c"), 5000);
        center.post(ada::ToastLevel::Info, QStringLiteral("d"), 5000);
        pump(20);
        CHECK(center.toasts().size() == 3);

        host.resize(300, 600);
        pump(30);
        for (ada::ToastWidget *toast : center.toasts()) {
            const QRect r(toast->mapTo(&host, QPoint(0, 0)), toast->size());
            CHECK(r.left() >= 16);
            CHECK(r.right() <= host.width() - 16);
        }

        CHECK(ada::applyTheme(QStringLiteral("dark")));
        pump(20);
        for (ada::ToastWidget *toast : center.toasts())
            CHECK(toast->property("toastLevel").toString().size() > 0);
        CHECK(!ada::applyTheme(QStringLiteral("light")));
    }

    // Pi setup dialog: candidates become an exclusive radio group, and an
    // empty candidate list only shows the custom browse action.
    {
        ada::PiSetupDialog withCandidates(
            {QStringLiteral("/tmp/pi-one"), QStringLiteral("/tmp/pi-two")});
        const auto radios = withCandidates.findChildren<QRadioButton *>(
            QStringLiteral("piCandidateRadio"));
        CHECK(radios.size() == 2);
        CHECK(withCandidates.findChild<QPushButton *>(QStringLiteral("piBrowseButton")));
        CHECK(withCandidates.findChild<QPushButton *>(QStringLiteral("piConfirmButton")));
        CHECK(withCandidates.selectedCommand().isEmpty());

        ada::PiSetupDialog withoutCandidates({});
        CHECK(withoutCandidates.findChildren<QRadioButton *>(
                  QStringLiteral("piCandidateRadio")).isEmpty());
        CHECK(withoutCandidates.findChild<QPushButton *>(QStringLiteral("piBrowseButton")));
        CHECK(withoutCandidates.findChild<QWidget *>(QStringLiteral("piCandidateGroup"))->isHidden());

        QTemporaryDir piRoot;
        CHECK(piRoot.isValid());
        const QString fakePi = piRoot.filePath(QStringLiteral("pi"));
        {
            QFile f(fakePi);
            CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write("#!/bin/sh\necho fake-pi 1.0\n");
            f.close();
            CHECK(f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                   QFileDevice::ExeOwner | QFileDevice::ReadGroup |
                                   QFileDevice::ExeGroup | QFileDevice::ReadOther |
                                   QFileDevice::ExeOther));
        }
        ada::PiSetupDialog validDialog({fakePi});
        validDialog.findChild<QPushButton *>(QStringLiteral("piConfirmButton"))->click();
        CHECK(validDialog.result() == QDialog::Accepted);
        CHECK(validDialog.selectedCommand() == QDir::cleanPath(fakePi));

        ada::PiSetupDialog invalidDialog({piRoot.filePath(QStringLiteral("missing-pi"))});
        invalidDialog.findChild<QPushButton *>(QStringLiteral("piConfirmButton"))->click();
        CHECK(invalidDialog.result() != QDialog::Accepted);
        CHECK(invalidDialog.selectedCommand().isEmpty());
        QLabel *errLabel = invalidDialog.findChild<QLabel *>(QStringLiteral("piErrorLabel"));
        CHECK(errLabel && !errLabel->isHidden() && !errLabel->text().isEmpty());
    }

    ada::ChatList list;
    for (int i = 0; i < 200; ++i) {
        auto m = std::make_shared<ada::ChatMessage>();
        if (i % 5 == 0) {
            m->role = ada::MsgRole::Tool;
            m->toolCallId = QStringLiteral("call-%1").arg(i);
            m->toolName = QStringLiteral("tool-%1").arg(i);
            m->toolHasCall = true;
            m->toolCallBody = QStringLiteral("echo tool-%1").arg(i);
            m->toolCallLength = m->toolCallBody.size();
            m->toolHasResult = true;
            m->toolResultBody = QStringLiteral("line1\nline2\nline3");
            m->toolResultLength = m->toolResultBody.size();
            m->toolDurationMs = 12;
            m->toolError = (i % 10 == 0);
            m->toolExpanded = m->toolError;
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
    CHECK(view.cachedHeightEntries() >= list.size()); // per-width height cache populated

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
    // All bubbles are left-aligned and use the full content width (no width cap).
    CHECK(extraRect.left() <= 8);
    CHECK(extraRect.width() >= view.viewport()->width() - 40);
    {
        int userRow = -1;
        int assistantRow = -1;
        for (int r = list.size() - 1; r >= 0; --r) {
            const QRect rect = view.rowViewportRect(r);
            if (!rect.isValid())
                continue;
            if (list.at(r)->role == ada::MsgRole::User && userRow < 0)
                userRow = r;
            if (list.at(r)->role == ada::MsgRole::Assistant && assistantRow < 0)
                assistantRow = r;
            if (userRow >= 0 && assistantRow >= 0)
                break;
        }
        CHECK(userRow >= 0);
        CHECK(assistantRow >= 0);
        const QRect ur = view.rowViewportRect(userRow);
        const QRect ar = view.rowViewportRect(assistantRow);
        CHECK(ur.left() <= 8);
        CHECK(ar.left() <= 8);
        CHECK(qAbs(ur.left() - ar.left()) <= 1);
        CHECK(qAbs(ur.width() - ar.width()) <= 2);
        CHECK(ur.width() >= view.viewport()->width() - 40);
        CHECK(ar.width() >= view.viewport()->width() - 40);
    }

    // Rapid resize should stay responsive and settle with last row fully visible.
    for (int i = 0; i < 12; ++i) {
        view.resize((i % 2 == 0) ? 640 : 900, 520);
        pump(8);
    }
    view.resize(820, 520);
    pump(220);
    const int entriesBefore = view.cachedHeightEntries();
    CHECK(entriesBefore >= list.size());
    view.resize(640, 520);
    pump(30);
    view.resize(820, 520);
    pump(80);
    CHECK(view.cachedHeightEntries() >= entriesBefore);
    const QRect settledRect = view.rowViewportRect(list.size() - 1);
    CHECK(settledRect.isValid());
    CHECK(settledRect.bottom() <= view.viewport()->height());
    CHECK(sb->value() == sb->maximum());

    // Hidden views defer measurement and bubble creation until shown again.
    {
        const int entriesBeforeHide = view.cachedHeightEntries();
        view.hide();
        pump(30);
        CHECK(view.visibleBubbleCount() == 0);
        for (int i = 0; i < 5; ++i) {
            auto hiddenMsg = std::make_shared<ada::ChatMessage>();
            hiddenMsg->role = ada::MsgRole::User;
            hiddenMsg->text = QStringLiteral("hidden append %1").arg(i);
            list.append(hiddenMsg);
        }
        pump(30);
        CHECK(view.cachedHeightEntries() == entriesBeforeHide);
        view.show();
        pump(150);
        CHECK(view.visibleBubbleCount() > 0);
        CHECK(view.cachedHeightEntries() >= entriesBeforeHide + 5);
        view.scrollToBottom();
        pump(80);
        CHECK(view.verticalScrollBar()->value() == view.verticalScrollBar()->maximum());
        const QRect hiddenTailRect = view.rowViewportRect(list.size() - 1);
        CHECK(hiddenTailRect.isValid());
        CHECK(hiddenTailRect.bottom() <= view.viewport()->height());
    }

    // MessageBubble: merged tool card, lazy content, preview tiers, error styling, copy helpers.
    {
        auto labelContains = [](ada::MessageBubble &bubble, const QString &needle) {
            for (QLabel *l : bubble.findChildren<QLabel *>()) {
                if (l->text().contains(needle))
                    return true;
            }
            return false;
        };

        auto call = std::make_shared<ada::ChatMessage>();
        call->role = ada::MsgRole::Tool;
        call->toolCallId = QStringLiteral("call_abc");
        call->toolName = QStringLiteral("bash");
        call->toolHasCall = true;
        call->toolCallBody = QStringLiteral("ls -la");
        call->toolCallLength = call->toolCallBody.size();
        call->toolHasResult = true;
        call->toolResultBody = QStringLiteral("file.txt");
        call->toolResultLength = call->toolResultBody.size();
        call->toolDurationMs = 12;
        call->toolError = false;
        ada::MessageBubble bubble;
        bubble.resize(600, 320);
        bubble.show();
        bubble.setMessage(call);
        pump(20);

        CHECK(labelContains(bubble, QStringLiteral("工具调用")));
        CHECK(!labelContains(bubble, QStringLiteral("call_abc")));
        CHECK(labelContains(bubble, QStringLiteral("已完成")));
        CHECK(labelContains(bubble, QStringLiteral("12ms")));
        CHECK(labelContains(bubble, QStringLiteral("14字")));
        CHECK(!labelContains(bubble, QStringLiteral("ls -la")));
        CHECK(!labelContains(bubble, QStringLiteral("file.txt")));
        QToolButton *toolToggle = bubble.findChild<QToolButton *>(QStringLiteral("toolToggle"));
        CHECK(toolToggle != nullptr);
        CHECK(toolToggle->text().contains(QStringLiteral("查看详情")));
        toolToggle->click();
        pump(20);
        CHECK(labelContains(bubble, QStringLiteral("调用:")));
        CHECK(labelContains(bubble, QStringLiteral("结果:")));
        CHECK(labelContains(bubble, QStringLiteral("ls -la")));
        CHECK(labelContains(bubble, QStringLiteral("file.txt")));
        toolToggle->click();
        pump(20);
        CHECK(!labelContains(bubble, QStringLiteral("ls -la")));
        CHECK(!labelContains(bubble, QStringLiteral("file.txt")));

        // Error result: failed marker, red styling and expanded body when requested.
        auto err = std::make_shared<ada::ChatMessage>();
        err->role = ada::MsgRole::Tool;
        err->toolCallId = QStringLiteral("call_err");
        err->toolName = QStringLiteral("bash");
        err->toolHasCall = true;
        err->toolCallBody = QStringLiteral("false");
        err->toolCallLength = 5;
        err->toolHasResult = true;
        err->toolResultBody = QStringLiteral("boom");
        err->toolResultLength = 4;
        err->toolDurationMs = 5;
        err->toolError = true;
        err->toolExpanded = true;
        bubble.setMessage(err);
        pump(20);
        CHECK(labelContains(bubble, QStringLiteral("失败")));
        CHECK(labelContains(bubble, QStringLiteral("boom")));
        bool redStyled = false;
        for (QLabel *l : bubble.findChildren<QLabel *>()) {
            if (l->text().contains(QStringLiteral("工具调用")) &&
                l->styleSheet().contains(ada::themeColors().errorColor.name()))
                redStyled = true;
        }
        CHECK(redStyled);

        // Tiered rendering: expanded tool body renders only first N chars until "显示全部".
        auto huge = std::make_shared<ada::ChatMessage>();
        huge->role = ada::MsgRole::Tool;
        huge->toolCallId = QStringLiteral("call_big");
        huge->toolName = QStringLiteral("bash");
        huge->toolHasCall = true;
        huge->toolCallBody = QStringLiteral("echo big");
        huge->toolCallLength = huge->toolCallBody.size();
        huge->toolHasResult = true;
        huge->toolResultBody = QString(10000, QLatin1Char('A')) + QStringLiteral("END_MARKER");
        huge->toolResultLength = huge->toolResultBody.size();
        huge->toolDurationMs = 99;
        huge->toolExpanded = true;
        bubble.setMessage(huge);
        pump(20);
        CHECK(!labelContains(bubble, QStringLiteral("END_MARKER")));
        QToolButton *toolMore = bubble.findChild<QToolButton *>(QStringLiteral("toolMore"));
        CHECK(toolMore != nullptr);
        CHECK(toolMore->isVisible());
        CHECK(toolMore->text().contains(QStringLiteral("显示全部")));
        toolMore->click();
        pump(20);
        CHECK(labelContains(bubble, QStringLiteral("END_MARKER")));
        CHECK(!toolMore->isVisible());

        // Thinking content is lazily created and previewed the same way.
        auto think = std::make_shared<ada::ChatMessage>();
        think->role = ada::MsgRole::Assistant;
        think->text = QStringLiteral("answer");
        think->thinking = QString(10000, QLatin1Char('T')) + QStringLiteral("THINK_END");
        think->thinkingLength = think->thinking.size();
        bubble.setMessage(think);
        pump(20);
        CHECK(!labelContains(bubble, QStringLiteral("THINK_END")));
        QToolButton *thinkToggle = bubble.findChild<QToolButton *>(QStringLiteral("thinkToggle"));
        CHECK(thinkToggle != nullptr);
        CHECK(thinkToggle->isVisible());
        thinkToggle->click();
        pump(20);
        CHECK(!labelContains(bubble, QStringLiteral("THINK_END")));
        QToolButton *thinkMore = bubble.findChild<QToolButton *>(QStringLiteral("thinkMore"));
        CHECK(thinkMore != nullptr);
        CHECK(thinkMore->isVisible());
        CHECK(thinkMore->text().contains(QStringLiteral("显示全部")));
        thinkMore->click();
        pump(20);
        CHECK(labelContains(bubble, QStringLiteral("THINK_END")));
        thinkToggle->click();
        pump(20);
        CHECK(!labelContains(bubble, QStringLiteral("THINK_END")));
        CHECK(bubble.findChild<QLabel *>(QStringLiteral("thinkBody")) == nullptr);

        // Copy helpers: selected text and full text.
        auto plain = std::make_shared<ada::ChatMessage>();
        plain->role = ada::MsgRole::Assistant;
        plain->text = QStringLiteral("hello selectable world");
        plain->markdown = std::make_shared<ada::IncrementalMarkdown>();
        bubble.setMessage(plain);
        pump(20);
        QLabel *contentLabel = bubble.findChild<QLabel *>(QStringLiteral("contentLabel"));
        CHECK(contentLabel != nullptr);
        contentLabel->setSelection(6, 10);
        pump(10);
        CHECK(bubble.hasSelectedText());
        CHECK(bubble.selectedText() == QStringLiteral("selectable"));
        CHECK(bubble.fullTextForCopy() == QStringLiteral("hello selectable world"));

        // Scheme C: all bubbles left-aligned; user has green bar + light green background.
        bubble.resize(600, 260);
        bubble.setMessage(plain);
        pump(20);
        QImage assistantImg(bubble.size(), QImage::Format_ARGB32_Premultiplied);
        assistantImg.fill(Qt::transparent);
        bubble.render(&assistantImg);
        const QColor assistantLeft = assistantImg.pixelColor(2, bubble.height() / 2);
        const QColor assistantMid = assistantImg.pixelColor(bubble.width() / 2, bubble.height() / 2);
        const QColor assistantRight = assistantImg.pixelColor(bubble.width() - 3, bubble.height() / 2);
        CHECK(assistantLeft != assistantMid);
        CHECK(assistantRight == assistantMid);

        auto userMsg = std::make_shared<ada::ChatMessage>();
        userMsg->role = ada::MsgRole::User;
        userMsg->text = QStringLiteral("my message");
        bubble.setMessage(userMsg);
        pump(20);
        QImage userImg(bubble.size(), QImage::Format_ARGB32_Premultiplied);
        userImg.fill(Qt::transparent);
        bubble.render(&userImg);
        const QColor userLeft = userImg.pixelColor(2, bubble.height() / 2);
        const QColor userMid = userImg.pixelColor(bubble.width() / 2, bubble.height() / 2);
        const QColor userRight = userImg.pixelColor(bubble.width() - 3, bubble.height() / 2);
        CHECK(userLeft == ada::themeColors().userBar);
        CHECK(userMid == ada::themeColors().userBg);
        CHECK(userRight == userMid);

        bubble.setMessage(err);
        pump(20);
        QImage errImg(bubble.size(), QImage::Format_ARGB32_Premultiplied);
        errImg.fill(Qt::transparent);
        bubble.render(&errImg);
        const QColor errBar = errImg.pixelColor(2, bubble.height() / 2);
        const QColor errMid = errImg.pixelColor(bubble.width() / 2, bubble.height() / 2);
        CHECK(errBar != errMid);
        CHECK(errBar.red() > errBar.green() && errBar.red() > errBar.blue());

        // Runtime theme switch updates palette and bubble colors.
        CHECK(ada::applyTheme(QStringLiteral("dark")));
        bubble.setMessage(userMsg);
        pump(20);
        QImage darkUserImg(bubble.size(), QImage::Format_ARGB32_Premultiplied);
        darkUserImg.fill(Qt::transparent);
        bubble.render(&darkUserImg);
        const QColor darkBar = darkUserImg.pixelColor(2, bubble.height() / 2);
        const QColor darkBg = darkUserImg.pixelColor(bubble.width() / 2, bubble.height() / 2);
        CHECK(darkBar == ada::themeColors().userBar);
        CHECK(darkBg == ada::themeColors().userBg);
        CHECK(darkBar != userLeft);
        CHECK(darkBg != userMid);
        CHECK(QApplication::palette().color(QPalette::Window) == ada::themeColors().window);
        CHECK(!ada::applyTheme(QStringLiteral("light")));
        CHECK(QApplication::palette().color(QPalette::Window) == ada::themeColors().window);

        // Deleting a bubble while its context menu is open must not delete the
        // stack-owned QMenu or touch the bubble after destruction.
        auto *doomed = new ada::MessageBubble;
        doomed->resize(400, 240);
        doomed->show();
        doomed->setMessage(plain);
        pump(20);
        bool menuOpened = false;
        QTimer::singleShot(30, [&]() {
            menuOpened = true;
            QWidget *popup = QApplication::activePopupWidget();
            doomed->deleteLater();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            if (popup) {
                popup->close();
            } else {
                for (QWidget *w : QApplication::topLevelWidgets()) {
                    if (qobject_cast<QMenu *>(w)) {
                        w->close();
                        break;
                    }
                }
            }
        });
        QContextMenuEvent menuEvent(QContextMenuEvent::Mouse, QPoint(10, 10),
                                    doomed->mapToGlobal(QPoint(10, 10)));
        QApplication::sendEvent(doomed, &menuEvent);
        CHECK(menuOpened);
    }

    std::printf("test_ui OK virtualized=%d/%d\n", view.visibleBubbleCount(), list.size());
    return 0;
}
