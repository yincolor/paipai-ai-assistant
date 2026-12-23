#include "core/attachments.h"
#include "core/chat_model.h"
#include "core/markdown.h"
#include "core/session_history.h"
#include "core/session_store.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTextStream>

#include <cstdio>

#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); return 1; } } while (0)

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);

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
    out << "{\"type\":\"message\",\"id\":\"tr1\",\"parentId\":\"a1\",\"message\":{\"role\":\"toolResult\",\"toolName\":\"bash\",\"isError\":false,\"content\":[{\"type\":\"text\",\"text\":\"file.txt\"}]}}\n";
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
    CHECK(items[2]->toolTitle.contains(QStringLiteral("bash")));
    CHECK(items[3]->kind == ada::HistoryKind::Tool);
    CHECK(items[3]->toolPhase == ada::ToolPhase::Result);
    CHECK(items[3]->toolBody == QStringLiteral("file.txt"));
    CHECK(cursor.atEof());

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

    std::printf("test_core OK\n");
    return 0;
}
