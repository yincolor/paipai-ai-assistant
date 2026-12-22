#include "markdown.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        failures++; \
    } \
} while (0)

static MarkdownBlock *parse(const char *text)
{
    return markdown_parse(text, -1);
}

static MarkdownBlock *first_child(MarkdownBlock *b)
{
    if (!b || !b->children || b->children->len == 0)
        return NULL;
    return g_ptr_array_index(b->children, 0);
}

static void test_plain_paragraph(void)
{
    MarkdownBlock *doc = parse("hello world");
    CHECK(doc != NULL);
    CHECK(doc->kind == MARKDOWN_DOC);
    MarkdownBlock *p = first_child(doc);
    CHECK(p && p->kind == MARKDOWN_PARAGRAPH);
    CHECK(p->markup && strcmp(p->markup, "hello world") == 0);
    markdown_block_free(doc);
}

static void test_html_escaped(void)
{
    MarkdownBlock *doc = parse("<script>alert('x')</script> & <b>");
    MarkdownBlock *p = first_child(doc);
    CHECK(p && p->markup != NULL);
    CHECK(strstr(p->markup, "&lt;script&gt;") != NULL);
    CHECK(strstr(p->markup, "<script>") == NULL);
    CHECK(strstr(p->markup, "&amp;") != NULL);
    markdown_block_free(doc);
}

static void test_emphasis_and_code(void)
{
    MarkdownBlock *doc = parse("**bold** *italic* `code` ~~del~~");
    MarkdownBlock *p = first_child(doc);
    CHECK(p && p->markup != NULL);
    CHECK(strstr(p->markup, "<b>bold</b>") != NULL);
    CHECK(strstr(p->markup, "<i>italic</i>") != NULL);
    CHECK(strstr(p->markup, "<tt>code</tt>") != NULL);
    CHECK(strstr(p->markup, "<s>del</s>") != NULL);
    markdown_block_free(doc);
}

static void test_heading(void)
{
    MarkdownBlock *doc = parse("## Title");
    MarkdownBlock *h = first_child(doc);
    CHECK(h && h->kind == MARKDOWN_HEADING);
    CHECK(h->level == 2);
    CHECK(h->markup && strstr(h->markup, "Title") != NULL);
    markdown_block_free(doc);
}

static void test_code_block(void)
{
    MarkdownBlock *doc = parse("```c\nint x = 1;\n```");
    MarkdownBlock *code = first_child(doc);
    CHECK(code && code->kind == MARKDOWN_CODE);
    CHECK(code->lang && strcmp(code->lang, "c") == 0);
    CHECK(code->code && strstr(code->code, "int x = 1;") != NULL);
    markdown_block_free(doc);
}

static void test_list(void)
{
    MarkdownBlock *doc = parse("- one\n- two\n- three");
    MarkdownBlock *ul = first_child(doc);
    CHECK(ul && ul->kind == MARKDOWN_LIST);
    CHECK(ul->ordered == FALSE);
    CHECK(ul->children && ul->children->len == 3);
    markdown_block_free(doc);

    doc = parse("3. a\n4. b");
    MarkdownBlock *ol = first_child(doc);
    CHECK(ol && ol->kind == MARKDOWN_LIST);
    CHECK(ol->ordered == TRUE);
    CHECK(ol->list_start == 3);
    CHECK(ol->children && ol->children->len == 2);
    markdown_block_free(doc);
}

static void test_entity_decoding(void)
{
    MarkdownBlock *doc = parse("A &amp; B &lt; C");
    MarkdownBlock *p = first_child(doc);
    CHECK(p && p->markup != NULL);
    /* &amp; decodes to & then re-escapes to &amp; (Pango). */
    CHECK(strstr(p->markup, "A &amp; B") != NULL);
    markdown_block_free(doc);
}

static void test_link(void)
{
    MarkdownBlock *doc = parse("[text](https://example.com/x?a=1&b=2)");
    MarkdownBlock *p = first_child(doc);
    CHECK(p && p->markup != NULL);
    CHECK(strstr(p->markup, "<a href=\"https://example.com/x?a=1&amp;b=2\">text</a>") != NULL);
    markdown_block_free(doc);
}

static void test_oversized_fallback(void)
{
    GString *big = g_string_new(NULL);
    for (int i = 0; i < 300 * 1024; i++)
        g_string_append_c(big, 'a');
    MarkdownBlock *doc = parse(big->str);
    CHECK(doc != NULL);
    CHECK(doc->kind == MARKDOWN_DOC);
    MarkdownBlock *p = first_child(doc);
    CHECK(p && p->kind == MARKDOWN_PARAGRAPH);
    CHECK(p->markup != NULL);
    markdown_block_free(doc);
    g_string_free(big, TRUE);
}

static void test_streaming_partial(void)
{
    /* Unclosed fence / emphasis must parse without crashing. */
    MarkdownBlock *doc = parse("```python\nprint('hi')\n");
    CHECK(doc != NULL);
    MarkdownBlock *code = first_child(doc);
    CHECK(code && code->kind == MARKDOWN_CODE);
    markdown_block_free(doc);

    doc = parse("**unclosed bold and `unclosed code");
    CHECK(doc != NULL);
    markdown_block_free(doc);

    doc = parse("");
    CHECK(doc != NULL);
    markdown_block_free(doc);
}

static void test_quote(void)
{
    MarkdownBlock *doc = parse("> quoted line");
    MarkdownBlock *q = first_child(doc);
    CHECK(q && q->kind == MARKDOWN_QUOTE);
    CHECK(q->children && q->children->len >= 1);
    markdown_block_free(doc);
}

int main(void)
{
    test_plain_paragraph();
    test_html_escaped();
    test_emphasis_and_code();
    test_heading();
    test_code_block();
    test_list();
    test_entity_decoding();
    test_link();
    test_oversized_fallback();
    test_streaming_partial();
    test_quote();

    if (failures) {
        fprintf(stderr, "%d test(s) failed\n", failures);
        return 1;
    }
    printf("test_markdown: all tests passed\n");
    return 0;
}
