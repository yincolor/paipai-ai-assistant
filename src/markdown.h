#ifndef ADA_MARKDOWN_H
#define ADA_MARKDOWN_H

#include <glib.h>

/* Pure (non-GTK) Markdown parser/renderer front-end built on top of MD4C.
 *
 * markdown_parse() takes a UTF-8 Markdown string and produces a tree of
 * MarkdownBlock nodes. Inline content of text-bearing blocks is rendered into
 * a Pango markup string (block->markup); code blocks carry verbatim text in
 * block->code. The caller (typically the GTK view layer) is responsible for
 * turning the tree into widgets; this module itself stays GTK-free so it can
 * be unit-tested without a display.
 */

typedef enum MarkdownBlockKind {
    MARKDOWN_DOC = 0,     /* root container */
    MARKDOWN_PARAGRAPH,   /* <p> */
    MARKDOWN_HEADING,     /* <h1>..<h6> (level) */
    MARKDOWN_CODE,        /* fenced / indented code block (code, lang) */
    MARKDOWN_QUOTE,       /* <blockquote> container */
    MARKDOWN_LIST,        /* <ul>/<ol> container (ordered, list_start) */
    MARKDOWN_LIST_ITEM,   /* <li> container (is_task, task_mark) */
    MARKDOWN_HR,          /* horizontal rule */
    MARKDOWN_TABLE,       /* table container (col_count) */
    MARKDOWN_THEAD,       /* table head container */
    MARKDOWN_TBODY,       /* table body container */
    MARKDOWN_TR,          /* table row container */
    MARKDOWN_TH,          /* table header cell (markup) */
    MARKDOWN_TD,          /* table data cell (markup) */
} MarkdownBlockKind;

typedef struct MarkdownBlock MarkdownBlock;

struct MarkdownBlock {
    MarkdownBlockKind kind;
    char *markup;         /* Pango markup (owned) for inline-bearing blocks */
    char *code;           /* verbatim code text (MARKDOWN_CODE only, owned) */
    char *lang;           /* code language hint (MARKDOWN_CODE only, owned) */
    int level;            /* MARKDOWN_HEADING level 1..6 */
    gboolean ordered;     /* MARKDOWN_LIST: TRUE => <ol>, FALSE => <ul> */
    int list_start;       /* MARKDOWN_LIST: ordered list start index */
    gboolean is_task;     /* MARKDOWN_LIST_ITEM: task list item */
    char task_mark;       /* MARKDOWN_LIST_ITEM: 'x'/'X'/' ' */
    int col_count;        /* MARKDOWN_TABLE */
    GPtrArray *children;  /* MarkdownBlock* for container kinds */
};

/* Parse UTF-8 Markdown into a block tree. Returns a MARKDOWN_DOC root (never
 * NULL). On oversized input or parser abort a plain-text fallback paragraph is
 * produced so callers always have something renderable. The caller owns the
 * result and must free it with markdown_block_free(). */
MarkdownBlock *markdown_parse(const char *text, gssize len);

void markdown_block_free(MarkdownBlock *block);

#endif /* ADA_MARKDOWN_H */
