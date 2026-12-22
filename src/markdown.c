#include "markdown.h"

#include <string.h>

#include "md4c.h"
#include "entity.h"

/* Input cap: keeps a single render (and 20 ms stream re-renders) bounded. */
#define MARKDOWN_MAX_INPUT (256u * 1024u)

typedef struct Frame {
    MarkdownBlock *block;
    GString *markup;   /* inline Pango markup accumulator */
    GString *code;     /* verbatim code block accumulator */
} Frame;

typedef struct Build {
    MarkdownBlock *root;
    GPtrArray *frames; /* Frame* stack */
    gboolean failed;
    gsize budget;      /* output budget counter (approximate) */
} Build;

static void escape_append(GString *out, const char *text, size_t len,
                          gboolean attr_context)
{
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)text[i];
        switch (c) {
        case '&': g_string_append(out, "&amp;"); break;
        case '<': g_string_append(out, "&lt;"); break;
        case '>': g_string_append(out, "&gt;"); break;
        case '"':
            if (attr_context)
                g_string_append(out, "&quot;");
            else
                g_string_append_c(out, (char)c);
            break;
        case '\'':
            if (attr_context)
                g_string_append(out, "&apos;");
            else
                g_string_append_c(out, (char)c);
            break;
        default:
            g_string_append_c(out, (char)c);
            break;
        }
    }
}

static void append_utf8_codepoint(GString *out, guint32 cp)
{
    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
        return;
    char buf[4];
    int n;
    if (cp < 0x80) {
        buf[0] = (char)cp;
        n = 1;
    } else if (cp < 0x800) {
        buf[0] = (char)(0xC0 | (cp >> 6));
        buf[1] = (char)(0x80 | (cp & 0x3F));
        n = 2;
    } else if (cp < 0x10000) {
        buf[0] = (char)(0xE0 | (cp >> 12));
        buf[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        buf[2] = (char)(0x80 | (cp & 0x3F));
        n = 3;
    } else {
        buf[0] = (char)(0xF0 | (cp >> 18));
        buf[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        buf[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        buf[3] = (char)(0x80 | (cp & 0x3F));
        n = 4;
    }
    g_string_append_len(out, buf, n);
}

static void append_codepoint(GString *out, guint32 cp, gboolean attr_context)
{
    if (cp == 0) {
        g_string_append(out, "\xEF\xBF\xBD");
        return;
    }
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
        return;
    if (cp == '&' || cp == '<' || cp == '>' ||
        (attr_context && (cp == '"' || cp == '\''))) {
        char tmp[4];
        tmp[0] = (char)cp;
        escape_append(out, tmp, 1, attr_context);
        return;
    }
    append_utf8_codepoint(out, cp);
}

static void append_entity(GString *out, const char *text, size_t len,
                          gboolean attr_context)
{
    guint32 cps[2] = { 0, 0 };
    int ncp = 0;

    if (len >= 4 && text[0] == '&' && text[1] == '#') {
        gboolean hex = (text[2] == 'x' || text[2] == 'X');
        unsigned long cp = 0;
        const char *p = text + (hex ? 3 : 2);
        const char *end = text + len - 1; /* skip trailing ';' */
        for (; p < end; p++) {
            unsigned char c = (unsigned char)*p;
            cp *= (hex ? 16u : 10u);
            if (hex) {
                if (c >= '0' && c <= '9')
                    cp += c - '0';
                else if (c >= 'a' && c <= 'f')
                    cp += c - 'a' + 10;
                else if (c >= 'A' && c <= 'F')
                    cp += c - 'A' + 10;
            } else if (c >= '0' && c <= '9') {
                cp += c - '0';
            }
        }
        cps[0] = (guint32)cp;
        ncp = 1;
    } else if (len >= 2 && text[len - 1] == ';') {
        const ENTITY *e = entity_lookup(text, len);
        if (e) {
            cps[0] = (guint32)e->codepoints[0];
            ncp = 1;
            if (e->codepoints[1]) {
                cps[1] = (guint32)e->codepoints[1];
                ncp = 2;
            }
        } else {
            escape_append(out, text, len, attr_context);
            return;
        }
    } else {
        escape_append(out, text, len, attr_context);
        return;
    }

    for (int i = 0; i < ncp; i++)
        append_codepoint(out, cps[i], attr_context);
}

/* Append an MD_ATTRIBUTE (e.g. link href, code lang) decoding entities and
 * escaping for the target context. */
static void attribute_append(GString *out, const MD_ATTRIBUTE *attr,
                             gboolean attr_context)
{
    if (!attr || !attr->text || attr->size == 0)
        return;
    const char *text = attr->text;
    MD_SIZE size = attr->size;
    if (!attr->substr_types || !attr->substr_offsets) {
        escape_append(out, text, size, attr_context);
        return;
    }
    MD_SIZE k = 0;
    while (attr->substr_offsets[k] < size) {
        MD_TEXTTYPE t = attr->substr_types[k];
        MD_SIZE start = attr->substr_offsets[k];
        MD_SIZE end = attr->substr_offsets[k + 1];
        if (t == MD_TEXT_ENTITY)
            append_entity(out, text + start, end - start, attr_context);
        else
            escape_append(out, text + start, end - start, attr_context);
        k++;
    }
}

static Frame *build_top(Build *b)
{
    if (!b->frames || b->frames->len == 0)
        return NULL;
    return g_ptr_array_index(b->frames, b->frames->len - 1);
}

static int enter_block_cb(MD_BLOCKTYPE type, void *detail, void *ud)
{
    Build *b = ud;
    if (b->failed)
        return -1;

    MarkdownBlock *blk = g_new0(MarkdownBlock, 1);
    blk->children = g_ptr_array_new_with_free_func(
        (GDestroyNotify)markdown_block_free);

    switch (type) {
    case MD_BLOCK_DOC:   blk->kind = MARKDOWN_DOC; break;
    case MD_BLOCK_QUOTE: blk->kind = MARKDOWN_QUOTE; break;
    case MD_BLOCK_UL:
        blk->kind = MARKDOWN_LIST;
        blk->ordered = FALSE;
        break;
    case MD_BLOCK_OL:
        blk->kind = MARKDOWN_LIST;
        blk->ordered = TRUE;
        blk->list_start = (int)((MD_BLOCK_OL_DETAIL *)detail)->start;
        break;
    case MD_BLOCK_LI: {
        MD_BLOCK_LI_DETAIL *d = detail;
        blk->kind = MARKDOWN_LIST_ITEM;
        blk->is_task = d->is_task ? TRUE : FALSE;
        blk->task_mark = d->task_mark;
        break;
    }
    case MD_BLOCK_HR: blk->kind = MARKDOWN_HR; break;
    case MD_BLOCK_H:
        blk->kind = MARKDOWN_HEADING;
        blk->level = (int)((MD_BLOCK_H_DETAIL *)detail)->level;
        break;
    case MD_BLOCK_CODE: {
        MD_BLOCK_CODE_DETAIL *d = detail;
        blk->kind = MARKDOWN_CODE;
        if (d->lang.size > 0) {
            GString *s = g_string_new(NULL);
            attribute_append(s, &d->lang, FALSE);
            if (s->len > 0)
                blk->lang = g_string_free(s, FALSE);
            else
                g_string_free(s, TRUE);
        }
        break;
    }
    case MD_BLOCK_HTML: blk->kind = MARKDOWN_PARAGRAPH; break;
    case MD_BLOCK_P:    blk->kind = MARKDOWN_PARAGRAPH; break;
    case MD_BLOCK_TABLE:
        blk->kind = MARKDOWN_TABLE;
        blk->col_count = (int)((MD_BLOCK_TABLE_DETAIL *)detail)->col_count;
        break;
    case MD_BLOCK_THEAD: blk->kind = MARKDOWN_THEAD; break;
    case MD_BLOCK_TBODY: blk->kind = MARKDOWN_TBODY; break;
    case MD_BLOCK_TR:    blk->kind = MARKDOWN_TR; break;
    case MD_BLOCK_TH:    blk->kind = MARKDOWN_TH; break;
    case MD_BLOCK_TD:    blk->kind = MARKDOWN_TD; break;
    default:             blk->kind = MARKDOWN_PARAGRAPH; break;
    }

    if (b->frames->len > 0) {
        Frame *parent = build_top(b);
        g_ptr_array_add(parent->block->children, blk);
    } else {
        b->root = blk;
    }

    Frame *f = g_new0(Frame, 1);
    f->block = blk;
    f->markup = g_string_new(NULL);
    f->code = g_string_new(NULL);
    g_ptr_array_add(b->frames, f);
    return 0;
}

static int leave_block_cb(MD_BLOCKTYPE type, void *detail, void *ud)
{
    Build *b = ud;
    (void)type;
    (void)detail;
    if (b->failed)
        return -1;
    if (!b->frames || b->frames->len == 0)
        return 0;

    Frame *f = build_top(b);
    g_ptr_array_set_size(b->frames, b->frames->len - 1);

    if (f->block->kind == MARKDOWN_CODE) {
        if (f->code && f->code->len > 0)
            f->block->code = g_string_free(f->code, FALSE);
        else if (f->code)
            g_string_free(f->code, TRUE);
        f->code = NULL;
    } else {
        if (f->markup && f->markup->len > 0)
            f->block->markup = g_string_free(f->markup, FALSE);
        else if (f->markup)
            g_string_free(f->markup, TRUE);
        f->markup = NULL;
    }
    g_free(f);
    return 0;
}

static int enter_span_cb(MD_SPANTYPE type, void *detail, void *ud)
{
    Build *b = ud;
    if (b->failed)
        return -1;
    Frame *top = build_top(b);
    if (!top)
        return 0;

    switch (type) {
    case MD_SPAN_EM:     g_string_append(top->markup, "<i>"); break;
    case MD_SPAN_STRONG: g_string_append(top->markup, "<b>"); break;
    case MD_SPAN_U:      g_string_append(top->markup, "<u>"); break;
    case MD_SPAN_DEL:    g_string_append(top->markup, "<s>"); break;
    case MD_SPAN_CODE:   g_string_append(top->markup, "<tt>"); break;
    case MD_SPAN_IMG:    g_string_append(top->markup, "<i>"); break;
    case MD_SPAN_A: {
        MD_SPAN_A_DETAIL *d = detail;
        g_string_append(top->markup, "<a href=\"");
        attribute_append(top->markup, &d->href, TRUE);
        g_string_append(top->markup, "\">");
        break;
    }
    default: break;
    }
    return 0;
}

static int leave_span_cb(MD_SPANTYPE type, void *detail, void *ud)
{
    Build *b = ud;
    (void)detail;
    if (b->failed)
        return -1;
    Frame *top = build_top(b);
    if (!top)
        return 0;

    switch (type) {
    case MD_SPAN_EM:     g_string_append(top->markup, "</i>"); break;
    case MD_SPAN_STRONG: g_string_append(top->markup, "</b>"); break;
    case MD_SPAN_U:      g_string_append(top->markup, "</u>"); break;
    case MD_SPAN_DEL:    g_string_append(top->markup, "</s>"); break;
    case MD_SPAN_CODE:   g_string_append(top->markup, "</tt>"); break;
    case MD_SPAN_IMG:    g_string_append(top->markup, "</i>"); break;
    case MD_SPAN_A:      g_string_append(top->markup, "</a>"); break;
    default: break;
    }
    return 0;
}

static int text_cb(MD_TEXTTYPE type, const MD_CHAR *text, MD_SIZE size,
                   void *ud)
{
    Build *b = ud;
    if (b->failed)
        return -1;
    Frame *top = build_top(b);
    if (!top)
        return 0;

    switch (type) {
    case MD_TEXT_NORMAL:
        escape_append(top->markup, text, size, FALSE);
        break;
    case MD_TEXT_NULLCHAR:
        g_string_append(top->markup, "\xEF\xBF\xBD");
        break;
    case MD_TEXT_BR:
        g_string_append_c(top->markup, '\n');
        break;
    case MD_TEXT_SOFTBR:
        g_string_append_c(top->markup, ' ');
        break;
    case MD_TEXT_ENTITY:
        append_entity(top->markup, text, size, FALSE);
        break;
    case MD_TEXT_CODE:
        if (top->block->kind == MARKDOWN_CODE)
            g_string_append_len(top->code, text, size);
        else
            escape_append(top->markup, text, size, FALSE);
        break;
    case MD_TEXT_HTML:
    case MD_TEXT_LATEXMATH:
    default:
        escape_append(top->markup, text, size, FALSE);
        break;
    }

    b->budget += (gsize)size;
    if (b->budget > (gsize)MARKDOWN_MAX_INPUT * 4u) {
        b->failed = TRUE;
        return -1;
    }
    return 0;
}

static void build_clear(Build *b)
{
    if (b->frames) {
        for (guint i = 0; i < b->frames->len; i++) {
            Frame *f = g_ptr_array_index(b->frames, i);
            if (f->markup)
                g_string_free(f->markup, TRUE);
            if (f->code)
                g_string_free(f->code, TRUE);
            g_free(f);
        }
        g_ptr_array_free(b->frames, TRUE);
        b->frames = NULL;
    }
    if (b->root) {
        markdown_block_free(b->root);
        b->root = NULL;
    }
}

static MarkdownBlock *new_plain_doc(const char *text, gssize len)
{
    MarkdownBlock *doc = g_new0(MarkdownBlock, 1);
    doc->kind = MARKDOWN_DOC;
    doc->children = g_ptr_array_new_with_free_func(
        (GDestroyNotify)markdown_block_free);
    MarkdownBlock *p = g_new0(MarkdownBlock, 1);
    p->kind = MARKDOWN_PARAGRAPH;
    p->children = g_ptr_array_new_with_free_func(
        (GDestroyNotify)markdown_block_free);
    GString *s = g_string_new(NULL);
    gboolean truncated = FALSE;
    gsize max = (gsize)MARKDOWN_MAX_INPUT;
    if ((gsize)len > max) {
        len = (gssize)max;
        truncated = TRUE;
    }
    escape_append(s, text, (size_t)len, FALSE);
    if (truncated)
        g_string_append(s, "\n[content truncated]");
    p->markup = g_string_free(s, FALSE);
    g_ptr_array_add(doc->children, p);
    return doc;
}

MarkdownBlock *markdown_parse(const char *text, gssize len)
{
    if (!text)
        text = "";
    if (len < 0)
        len = (gssize)strlen(text);
    if ((gsize)len > (gsize)MARKDOWN_MAX_INPUT)
        return new_plain_doc(text, len);

    Build b;
    memset(&b, 0, sizeof(b));
    b.frames = g_ptr_array_new();

    MD_PARSER p;
    memset(&p, 0, sizeof(p));
    p.abi_version = 0;
    p.flags = MD_DIALECT_GITHUB | MD_FLAG_NOHTML;
    p.enter_block = enter_block_cb;
    p.leave_block = leave_block_cb;
    p.enter_span = enter_span_cb;
    p.leave_span = leave_span_cb;
    p.text = text_cb;

    int rc = md_parse(text, (MD_SIZE)len, &p, &b);

    if (rc != 0 || !b.root || !b.frames || b.frames->len != 0) {
        build_clear(&b);
        return new_plain_doc(text, len);
    }

    /* Free the now-empty frame stack (all frames popped by leave_block). */
    g_ptr_array_free(b.frames, TRUE);
    return b.root;
}

void markdown_block_free(MarkdownBlock *block)
{
    if (!block)
        return;
    g_free(block->markup);
    g_free(block->code);
    g_free(block->lang);
    if (block->children)
        g_ptr_array_free(block->children, TRUE);
    g_free(block);
}
