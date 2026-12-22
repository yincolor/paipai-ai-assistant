#include "ui/markdown_view.h"

#include "markdown.h"
#include "i18n.h"
#include "ui/icons.h"

typedef struct {
    MarkdownLinkActivate on_link;
    gpointer user_data;
} ViewCtx;

typedef struct {
    MarkdownLinkActivate on_link;
    gpointer user_data;
} LinkCtx;

static gboolean on_link_activated(GtkLabel *label, const char *uri,
                                  gpointer user_data)
{
    (void)user_data;
    LinkCtx *ctx = g_object_get_data(G_OBJECT(label), "ada-md-link");
    if (ctx && ctx->on_link)
        return ctx->on_link(uri, ctx->user_data);
    return FALSE;
}

static GtkWidget *make_markup_label(const char *markup, ViewCtx *vc)
{
    GtkWidget *label = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_selectable(GTK_LABEL(label), TRUE);
    gtk_widget_set_focusable(label, FALSE);
    gtk_widget_set_hexpand(label, TRUE);
    if (markup && *markup) {
        gtk_label_set_markup(GTK_LABEL(label), markup);
        if (vc && vc->on_link) {
            LinkCtx *ctx = g_new0(LinkCtx, 1);
            ctx->on_link = vc->on_link;
            ctx->user_data = vc->user_data;
            g_object_set_data_full(G_OBJECT(label), "ada-md-link", ctx, g_free);
            g_signal_connect(label, "activate-link",
                             G_CALLBACK(on_link_activated), NULL);
        }
    }
    return label;
}

static GtkWidget *make_code_label(const char *code)
{
    GtkWidget *label = gtk_label_new(code ? code : "");
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_selectable(GTK_LABEL(label), TRUE);
    gtk_widget_set_focusable(label, FALSE);
    gtk_widget_set_hexpand(label, TRUE);
    gtk_widget_add_css_class(label, "monospace");
    return label;
}

static void on_copy_clicked(GtkButton *button, gpointer user_data)
{
    (void)user_data;
    const char *code = g_object_get_data(G_OBJECT(button), "ada-code");
    if (!code)
        return;
    GdkClipboard *cb = gtk_widget_get_clipboard(GTK_WIDGET(button));
    gdk_clipboard_set_text(cb, code);
}

static void build_into(GtkWidget *parent, MarkdownBlock *block, ViewCtx *vc);

static void append_heading(GtkWidget *parent, MarkdownBlock *block, ViewCtx *vc)
{
    static const char *sizes[] = {
        "xx-large", "x-large", "large", "large", "medium", "medium"
    };
    int idx = block->level >= 1 && block->level <= 6 ? block->level - 1 : 5;
    GString *s = g_string_new(NULL);
    g_string_append_printf(s, "<span size=\"%s\" weight=\"bold\">",
                           sizes[idx]);
    if (block->markup)
        g_string_append(s, block->markup);
    g_string_append(s, "</span>");
    GtkWidget *label = make_markup_label(s->str, vc);
    g_string_free(s, TRUE);
    gtk_widget_add_css_class(label, "ada-md-heading");
    gtk_widget_set_margin_top(label, 6);
    gtk_widget_set_margin_bottom(label, 2);
    gtk_box_append(GTK_BOX(parent), label);
}

static void append_code(GtkWidget *parent, MarkdownBlock *block, ViewCtx *vc)
{
    (void)vc;
    GtkWidget *frame = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_add_css_class(frame, "ada-md-code");
    gtk_widget_set_margin_top(frame, 4);
    gtk_widget_set_margin_bottom(frame, 4);
    gtk_widget_set_hexpand(frame, TRUE);

    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_add_css_class(header, "ada-md-code-header");
    GtkWidget *lang_lbl = gtk_label_new(block->lang ? block->lang : "");
    gtk_widget_add_css_class(lang_lbl, "dim-label");
    gtk_widget_add_css_class(lang_lbl, "monospace");
    gtk_widget_set_halign(lang_lbl, GTK_ALIGN_START);
    gtk_widget_set_hexpand(lang_lbl, TRUE);
    gtk_box_append(GTK_BOX(header), lang_lbl);
    GtkWidget *copy_btn = ada_icon_button_new("copy", tr("复制"));
    if (block->code && *block->code)
        g_object_set_data_full(G_OBJECT(copy_btn), "ada-code",
                               g_strdup(block->code), g_free);
    g_signal_connect(copy_btn, "clicked", G_CALLBACK(on_copy_clicked), NULL);
    gtk_box_append(GTK_BOX(header), copy_btn);
    gtk_box_append(GTK_BOX(frame), header);

    GtkWidget *label = make_code_label(block->code);
    gtk_box_append(GTK_BOX(frame), label);
    gtk_box_append(GTK_BOX(parent), frame);
}

static void append_quote(GtkWidget *parent, MarkdownBlock *block, ViewCtx *vc)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_add_css_class(box, "ada-md-quote");
    gtk_widget_set_margin_top(box, 2);
    gtk_widget_set_margin_bottom(box, 2);
    if (block->markup && *block->markup)
        gtk_box_append(GTK_BOX(box), make_markup_label(block->markup, vc));
    for (guint i = 0; i < block->children->len; i++)
        build_into(box, g_ptr_array_index(block->children, i), vc);
    gtk_box_append(GTK_BOX(parent), box);
}

static void append_list(GtkWidget *parent, MarkdownBlock *block, ViewCtx *vc)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
    gtk_widget_add_css_class(box, "ada-md-list");
    gtk_widget_set_margin_start(box, 4);
    int idx = block->list_start > 0 ? block->list_start : 1;
    for (guint i = 0; i < block->children->len; i++) {
        MarkdownBlock *item = g_ptr_array_index(block->children, i);
        if (item->kind != MARKDOWN_LIST_ITEM) {
            build_into(box, item, vc);
            continue;
        }
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);

        char *marker = NULL;
        if (item->is_task)
            marker = g_strdup(item->task_mark == ' ' ? "[ ]" : "[x]");
        else if (block->ordered)
            marker = g_strdup_printf("%d.", idx++);
        else
            marker = g_strdup("•");
        GtkWidget *marker_lbl = gtk_label_new(marker);
        g_free(marker);
        gtk_widget_set_valign(marker_lbl, GTK_ALIGN_START);
        gtk_widget_set_focusable(marker_lbl, FALSE);
        gtk_widget_add_css_class(marker_lbl, "ada-md-list-marker");
        gtk_box_append(GTK_BOX(row), marker_lbl);

        GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        gtk_widget_set_hexpand(content, TRUE);
        if (item->markup && *item->markup)
            gtk_box_append(GTK_BOX(content),
                           make_markup_label(item->markup, vc));
        for (guint j = 0; j < item->children->len; j++)
            build_into(content, g_ptr_array_index(item->children, j), vc);
        gtk_box_append(GTK_BOX(row), content);
        gtk_box_append(GTK_BOX(box), row);
    }
    gtk_box_append(GTK_BOX(parent), box);
}

static void append_table(GtkWidget *parent, MarkdownBlock *block, ViewCtx *vc)
{
    GtkWidget *grid = gtk_grid_new();
    gtk_widget_add_css_class(grid, "ada-md-table");
    gtk_grid_set_row_spacing(GTK_GRID(grid), 2);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_widget_set_hexpand(grid, TRUE);
    gtk_widget_set_margin_top(grid, 4);
    gtk_widget_set_margin_bottom(grid, 4);

    int row = 0;
    for (guint s = 0; s < block->children->len; s++) {
        MarkdownBlock *section = g_ptr_array_index(block->children, s);
        if (section->kind != MARKDOWN_THEAD &&
            section->kind != MARKDOWN_TBODY)
            continue;
        for (guint r = 0; r < section->children->len; r++) {
            MarkdownBlock *tr = g_ptr_array_index(section->children, r);
            if (tr->kind != MARKDOWN_TR)
                continue;
            int col = 0;
            for (guint c = 0; c < tr->children->len; c++) {
                MarkdownBlock *cell = g_ptr_array_index(tr->children, c);
                if (cell->kind != MARKDOWN_TH && cell->kind != MARKDOWN_TD)
                    continue;
                GString *m = g_string_new(NULL);
                if (cell->kind == MARKDOWN_TH)
                    g_string_append(m, "<b>");
                if (cell->markup)
                    g_string_append(m, cell->markup);
                if (cell->kind == MARKDOWN_TH)
                    g_string_append(m, "</b>");
                GtkWidget *label = make_markup_label(m->str, vc);
                g_string_free(m, TRUE);
                gtk_widget_set_halign(label, GTK_ALIGN_START);
                gtk_widget_set_valign(label, GTK_ALIGN_START);
                gtk_grid_attach(GTK_GRID(grid), label, col, row, 1, 1);
                col++;
            }
            row++;
        }
    }
    gtk_box_append(GTK_BOX(parent), grid);
}

static void build_into(GtkWidget *parent, MarkdownBlock *block, ViewCtx *vc)
{
    if (!block)
        return;
    switch (block->kind) {
    case MARKDOWN_PARAGRAPH:
        gtk_box_append(GTK_BOX(parent), make_markup_label(block->markup, vc));
        break;
    case MARKDOWN_HEADING:
        append_heading(parent, block, vc);
        break;
    case MARKDOWN_CODE:
        append_code(parent, block, vc);
        break;
    case MARKDOWN_QUOTE:
        append_quote(parent, block, vc);
        break;
    case MARKDOWN_LIST:
        append_list(parent, block, vc);
        break;
    case MARKDOWN_HR: {
        GtkWidget *sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_widget_add_css_class(sep, "ada-md-hr");
        gtk_widget_set_margin_top(sep, 6);
        gtk_widget_set_margin_bottom(sep, 6);
        gtk_box_append(GTK_BOX(parent), sep);
        break;
    }
    case MARKDOWN_TABLE:
        append_table(parent, block, vc);
        break;
    case MARKDOWN_DOC:
        for (guint i = 0; i < block->children->len; i++)
            build_into(parent, g_ptr_array_index(block->children, i), vc);
        break;
    default:
        break;
    }
}

GtkWidget *markdown_view_new(const char *markdown,
                             MarkdownLinkActivate on_link,
                             gpointer user_data)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_hexpand(box, TRUE);
    gtk_widget_set_valign(box, GTK_ALIGN_START);
    gtk_widget_add_css_class(box, "ada-markdown");
    markdown_view_set_markdown(box, markdown, on_link, user_data);
    return box;
}

void markdown_view_set_markdown(GtkWidget *view, const char *markdown,
                                MarkdownLinkActivate on_link,
                                gpointer user_data)
{
    g_return_if_fail(GTK_IS_BOX(view));

    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(view)) != NULL)
        gtk_box_remove(GTK_BOX(view), child);

    if (!markdown || !*markdown)
        return;

    MarkdownBlock *root = markdown_parse(markdown, -1);
    ViewCtx vc = { on_link, user_data };
    for (guint i = 0; i < root->children->len; i++)
        build_into(view, g_ptr_array_index(root->children, i), &vc);
    markdown_block_free(root);
}
