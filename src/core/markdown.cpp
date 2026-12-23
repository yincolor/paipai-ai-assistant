#include "markdown.h"

extern "C" {
#include "entity.h"
}
#include "md4c.h"

#include <QByteArray>
#include <QString>
#include <QVector>

namespace ada {
namespace {

struct BlockFrame {
    QString closer;
    MD_BLOCKTYPE type = MD_BLOCK_DOC;
    bool inCode = false;
};

struct ParseState {
    QString html;
    QString codeLang;
    QVector<BlockFrame> stack;
    bool failed = false;
};

const int kMaxMarkdownChars = 256 * 1024;

QString escapeHtml(const char *data, size_t size)
{
    return QString::fromUtf8(data, static_cast<int>(size)).toHtmlEscaped();
}

QString decodeEntity(const char *data, size_t size)
{
    if (size >= 3 && data[0] == '&' && data[1] == '#') {
        bool hex = (size >= 4 && (data[2] == 'x' || data[2] == 'X'));
        size_t i = hex ? 3 : 2;
        unsigned long cp = 0;
        bool any = false;
        for (; i < size && data[i] != ';'; ++i) {
            unsigned digit = 0;
            const char c = data[i];
            if (c >= '0' && c <= '9')
                digit = static_cast<unsigned>(c - '0');
            else if (hex && c >= 'a' && c <= 'f')
                digit = static_cast<unsigned>(c - 'a' + 10);
            else if (hex && c >= 'A' && c <= 'F')
                digit = static_cast<unsigned>(c - 'A' + 10);
            else
                return escapeHtml(data, size);
            any = true;
            if (hex)
                cp = (cp << 4) | digit;
            else
                cp = cp * 10 + digit;
            if (cp > 0x10FFFF)
                return escapeHtml(data, size);
        }
        if (any && i < size && data[i] == ';' && cp != 0 && !(cp >= 0xD800 && cp <= 0xDFFF)) {
            char32_t u[2] = {static_cast<char32_t>(cp), 0};
            return QString::fromUcs4(u, 1).toHtmlEscaped();
        }
        return escapeHtml(data, size);
    }

    const ENTITY *ent = entity_lookup(data, size);
    if (!ent)
        return escapeHtml(data, size);
    char32_t u[2] = {static_cast<char32_t>(ent->codepoints[0]),
                     static_cast<char32_t>(ent->codepoints[1])};
    return (ent->codepoints[1] ? QString::fromUcs4(u, 2)
                               : QString::fromUcs4(u, 1)).toHtmlEscaped();
}

void appendAttr(QString &out, const MD_ATTRIBUTE &attr)
{
    if (attr.size > 0)
        out += QString::fromUtf8(attr.text, static_cast<int>(attr.size));
}

int onEnterBlock(MD_BLOCKTYPE type, void *detail, void *userdata)
{
    ParseState *st = static_cast<ParseState *>(userdata);
    BlockFrame frame;
    frame.type = type;
    switch (type) {
    case MD_BLOCK_DOC:
        break;
    case MD_BLOCK_QUOTE:
        st->html += QStringLiteral("<blockquote>");
        frame.closer = QStringLiteral("</blockquote>");
        break;
    case MD_BLOCK_UL:
        st->html += QStringLiteral("<ul>");
        frame.closer = QStringLiteral("</ul>");
        break;
    case MD_BLOCK_OL: {
        const auto *d = static_cast<MD_BLOCK_OL_DETAIL *>(detail);
        st->html += QStringLiteral("<ol");
        if (d && d->start != 1)
            st->html += QStringLiteral(" start=\"%1\"").arg(d->start);
        st->html += QStringLiteral(">");
        frame.closer = QStringLiteral("</ol>");
        break;
    }
    case MD_BLOCK_LI: {
        const auto *d = static_cast<MD_BLOCK_LI_DETAIL *>(detail);
        st->html += QStringLiteral("<li>");
        if (d && d->is_task) {
            st->html += (d->task_mark == 'x' || d->task_mark == 'X')
                            ? QStringLiteral("[x] ")
                            : QStringLiteral("[ ] ");
        }
        frame.closer = QStringLiteral("</li>");
        break;
    }
    case MD_BLOCK_HR:
        st->html += QStringLiteral("<hr/>");
        break;
    case MD_BLOCK_H: {
        const auto *d = static_cast<MD_BLOCK_H_DETAIL *>(detail);
        const int level = d ? qBound(1, static_cast<int>(d->level), 6) : 1;
        st->html += QStringLiteral("<h%1>").arg(level);
        frame.closer = QStringLiteral("</h%1>").arg(level);
        break;
    }
    case MD_BLOCK_CODE: {
        const auto *d = static_cast<MD_BLOCK_CODE_DETAIL *>(detail);
        st->codeLang = d ? QString::fromUtf8(d->lang.text, static_cast<int>(d->lang.size)) : QString();
        st->html += QStringLiteral("<pre style=\"white-space: pre-wrap;\">");
        frame.closer = QStringLiteral("</pre>");
        frame.inCode = true;
        break;
    }
    case MD_BLOCK_HTML:
        st->html += QStringLiteral("<p>");
        frame.closer = QStringLiteral("</p>");
        break;
    case MD_BLOCK_P:
        st->html += QStringLiteral("<p>");
        frame.closer = QStringLiteral("</p>");
        break;
    case MD_BLOCK_TABLE:
        st->html += QStringLiteral("<table border=\"1\" cellspacing=\"0\" cellpadding=\"4\">");
        frame.closer = QStringLiteral("</table>");
        break;
    case MD_BLOCK_THEAD:
    case MD_BLOCK_TBODY:
        break;
    case MD_BLOCK_TR:
        st->html += QStringLiteral("<tr>");
        frame.closer = QStringLiteral("</tr>");
        break;
    case MD_BLOCK_TH:
        st->html += QStringLiteral("<th align=\"left\">");
        frame.closer = QStringLiteral("</th>");
        break;
    case MD_BLOCK_TD:
        st->html += QStringLiteral("<td>");
        frame.closer = QStringLiteral("</td>");
        break;
    }
    st->stack.push_back(frame);
    return 0;
}

int onLeaveBlock(MD_BLOCKTYPE type, void *detail, void *userdata)
{
    (void)type;
    (void)detail;
    ParseState *st = static_cast<ParseState *>(userdata);
    if (!st->stack.isEmpty()) {
        BlockFrame f = st->stack.takeLast();
        st->html += f.closer;
    }
    return 0;
}

int onEnterSpan(MD_SPANTYPE type, void *detail, void *userdata)
{
    ParseState *st = static_cast<ParseState *>(userdata);
    QString closer;
    switch (type) {
    case MD_SPAN_EM:
        st->html += QStringLiteral("<i>");
        closer = QStringLiteral("</i>");
        break;
    case MD_SPAN_STRONG:
        st->html += QStringLiteral("<b>");
        closer = QStringLiteral("</b>");
        break;
    case MD_SPAN_U:
        st->html += QStringLiteral("<u>");
        closer = QStringLiteral("</u>");
        break;
    case MD_SPAN_A: {
        const auto *d = static_cast<MD_SPAN_A_DETAIL *>(detail);
        st->html += QStringLiteral("<a href=\"");
        if (d) {
            st->html += QString::fromUtf8(d->href.text, static_cast<int>(d->href.size)).toHtmlEscaped();
        }
        st->html += QStringLiteral("\">");
        closer = QStringLiteral("</a>");
        break;
    }
    case MD_SPAN_IMG:
        st->html += QStringLiteral("<span style=\"color: gray;\">[图片]</span>");
        closer = QString();
        break;
    case MD_SPAN_CODE:
        st->html += QStringLiteral("<code style=\"font-family: monospace;\">");
        closer = QStringLiteral("</code>");
        break;
    case MD_SPAN_DEL:
        st->html += QStringLiteral("<s>");
        closer = QStringLiteral("</s>");
        break;
    case MD_SPAN_LATEXMATH:
    case MD_SPAN_LATEXMATH_DISPLAY:
        st->html += QStringLiteral("<code>");
        closer = QStringLiteral("</code>");
        break;
    case MD_SPAN_WIKILINK: {
        const auto *d = static_cast<MD_SPAN_WIKILINK_DETAIL *>(detail);
        st->html += QStringLiteral("[");
        if (d)
            st->html += escapeHtml(d->target.text, d->target.size);
        st->html += QStringLiteral("]");
        closer = QString();
        break;
    }
    }
    BlockFrame f;
    f.closer = closer;
    st->stack.push_back(f);
    return 0;
}

int onLeaveSpan(MD_SPANTYPE type, void *detail, void *userdata)
{
    (void)type;
    (void)detail;
    ParseState *st = static_cast<ParseState *>(userdata);
    if (!st->stack.isEmpty()) {
        BlockFrame f = st->stack.takeLast();
        st->html += f.closer;
    }
    return 0;
}

int onText(MD_TEXTTYPE type, const MD_CHAR *text, MD_SIZE size, void *userdata)
{
    ParseState *st = static_cast<ParseState *>(userdata);
    QString s;
    switch (type) {
    case MD_TEXT_NULLCHAR:
        s = QStringLiteral("\uFFFD");
        break;
    case MD_TEXT_BR:
        s = QStringLiteral("<br/>");
        break;
    case MD_TEXT_SOFTBR:
        s = QStringLiteral(" ");
        break;
    case MD_TEXT_ENTITY:
        s = decodeEntity(text, size);
        break;
    case MD_TEXT_CODE: {
        QString raw = QString::fromUtf8(text, static_cast<int>(size)).toHtmlEscaped();
        bool inCodeBlock = false;
        if (!st->stack.isEmpty())
            inCodeBlock = st->stack.last().inCode;
        if (!inCodeBlock)
            raw.replace(QLatin1Char('\n'), QLatin1Char(' '));
        s = raw;
        break;
    }
    case MD_TEXT_HTML:
    case MD_TEXT_LATEXMATH:
    case MD_TEXT_NORMAL:
    default:
        s = escapeHtml(text, size);
        break;
    }
    st->html += s;
    return 0;
}

} // namespace

QString markdownToHtml(const QString &markdown)
{
    QString input = markdown;
    bool truncated = false;
    if (input.size() > kMaxMarkdownChars) {
        input.truncate(kMaxMarkdownChars);
        truncated = true;
    }
    if (input.trimmed().isEmpty())
        return QString();

    QByteArray bytes = input.toUtf8();
    ParseState st;
    MD_PARSER parser = {};
    parser.abi_version = 0;
    parser.flags = MD_DIALECT_GITHUB | MD_FLAG_NOHTML;
    parser.enter_block = onEnterBlock;
    parser.leave_block = onLeaveBlock;
    parser.enter_span = onEnterSpan;
    parser.leave_span = onLeaveSpan;
    parser.text = onText;
    int rc = md_parse(bytes.constData(), static_cast<MD_SIZE>(bytes.size()), &parser, &st);
    if (rc != 0 || st.html.isEmpty()) {
        QString fallback = plainTextToHtml(input);
        return fallback;
    }
    if (truncated)
        st.html += QStringLiteral("<p><i>…（内容过长，已截断）</i></p>");
    return st.html;
}

QString plainTextToHtml(const QString &text)
{
    QString escaped = text.toHtmlEscaped();
    escaped.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    escaped.replace(QLatin1Char('\n'), QLatin1String("<br/>"));
    return QStringLiteral("<p style=\"white-space: pre-wrap;\">") + escaped + QStringLiteral("</p>");
}

} // namespace ada
