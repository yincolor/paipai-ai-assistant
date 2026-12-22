#include "ui/bash_panel.h"

#include <string.h>

#include "i18n.h"
#include "pi_core/json_util.h"
#include "ui/icons.h"

#define BASH_OUTPUT_MAX_CHARS 200000

struct BashPanel {
    GtkWidget *root;
    GtkWidget *body;
    GtkWidget *entry;
    GtkWidget *run_button;
    GtkWidget *abort_button;
    GtkWidget *exclude_check;
    GtkWidget *output_view;
    GtkTextBuffer *output_buffer;
    GtkWidget *status_label;

    BashPanelSendFn send_fn;
    BashPanelAbortFn abort_fn;
    gpointer user_data;

    gboolean running;
    char *current_id;
    gint64 start_us;
    gboolean received_output;
    GString *pending_bytes;
    int ansi_state;
};

static void bash_panel_append_text(BashPanel *panel, const char *text, gsize len)
{
    if (!panel || !panel->output_buffer || !text || len == 0)
        return;
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(panel->output_buffer, &end);
    gtk_text_buffer_insert(panel->output_buffer, &end, text, (gint)len);

    gint chars = gtk_text_buffer_get_char_count(panel->output_buffer);
    if (chars > BASH_OUTPUT_MAX_CHARS) {
        GtkTextIter start, cut;
        gtk_text_buffer_get_start_iter(panel->output_buffer, &start);
        gtk_text_buffer_get_iter_at_offset(
            panel->output_buffer, &cut, chars - BASH_OUTPUT_MAX_CHARS);
        gtk_text_buffer_delete(panel->output_buffer, &start, &cut);
    }

    gtk_text_buffer_get_end_iter(panel->output_buffer, &end);
    gtk_text_buffer_place_cursor(panel->output_buffer, &end);
    if (panel->output_view) {
        gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(panel->output_view),
                                     gtk_text_buffer_get_insert(
                                         panel->output_buffer),
                                     0.0, FALSE, 0, 0);
    }
}

static gboolean is_incomplete_utf8_prefix(const char *p, gsize len)
{
    if (len == 0 || len >= 4)
        return FALSE;
    unsigned char c = (unsigned char)p[0];
    gsize need = 0;
    if ((c & 0xE0) == 0xC0)
        need = 2;
    else if ((c & 0xF0) == 0xE0)
        need = 3;
    else if ((c & 0xF8) == 0xF0)
        need = 4;
    else
        return FALSE;
    if (len >= need)
        return FALSE;
    for (gsize i = 1; i < len; i++) {
        if (((unsigned char)p[i] & 0xC0) != 0x80)
            return FALSE;
    }
    return TRUE;
}

/* Filter ANSI escape sequences and control characters while preserving
 * newlines/tabs, handle incomplete UTF-8 tails across chunk boundaries, and
 * append the result to the output view. */
static void bash_panel_feed(BashPanel *panel, const char *data, gsize len,
                            gboolean final)
{
    if (!panel || !panel->pending_bytes)
        return;
    if (data && len > 0)
        g_string_append_len(panel->pending_bytes, data, (gssize)len);

    GString *filtered = g_string_new(NULL);
    for (gsize i = 0; i < panel->pending_bytes->len; i++) {
        unsigned char c = (unsigned char)panel->pending_bytes->str[i];
        switch (panel->ansi_state) {
        case 0:
            if (c == 0x1b) {
                panel->ansi_state = 1;
            } else if (c < 0x20 && c != '\n' && c != '\t') {
                /* drop other control chars (e.g. CR) */
            } else if (c == 0x7f) {
                /* drop DEL */
            } else {
                g_string_append_c(filtered, (char)c);
            }
            break;
        case 1: /* after ESC */
            if (c == '[')
                panel->ansi_state = 2;
            else if (c == ']')
                panel->ansi_state = 3;
            else if (c == '(' || c == ')' || c == '*' || c == '+')
                panel->ansi_state = 4;
            else
                panel->ansi_state = 0;
            break;
        case 2: /* CSI */
            if (c >= 0x40 && c <= 0x7e)
                panel->ansi_state = 0;
            break;
        case 3: /* OSC */
            if (c == 0x07)
                panel->ansi_state = 0;
            else if (c == 0x1b)
                panel->ansi_state = 5;
            break;
        case 4: /* single-char sequence (ESC ( etc.) */
            panel->ansi_state = 0;
            break;
        case 5: /* OSC after ESC */
            panel->ansi_state = (c == '\\') ? 0 : 3;
            break;
        default:
            panel->ansi_state = 0;
            break;
        }
    }
    g_string_truncate(panel->pending_bytes, 0);

    if (filtered->len > 0) {
        gsize flush_len = filtered->len;
        const char *invalid = NULL;
        if (!g_utf8_validate(filtered->str, (gssize)filtered->len, &invalid)) {
            gsize off = (gsize)(invalid - filtered->str);
            gsize rem = filtered->len - off;
            if (!final && is_incomplete_utf8_prefix(invalid, rem)) {
                flush_len = off;
                g_string_append_len(panel->pending_bytes, invalid,
                                    (gssize)rem);
            } else {
                char *valid = g_utf8_make_valid(filtered->str,
                                                (gssize)filtered->len);
                bash_panel_append_text(panel, valid, strlen(valid));
                g_free(valid);
                g_string_free(filtered, TRUE);
                return;
            }
        }
        if (flush_len > 0)
            bash_panel_append_text(panel, filtered->str, flush_len);
    }
    g_string_free(filtered, TRUE);
}

static void bash_panel_set_running_ui(BashPanel *panel, gboolean running)
{
    panel->running = running;
    if (panel->run_button)
        gtk_widget_set_sensitive(panel->run_button, !running);
    if (panel->abort_button)
        gtk_widget_set_sensitive(panel->abort_button, running);
    if (panel->entry)
        gtk_widget_set_sensitive(panel->entry, !running);
}

static void bash_panel_clear_current_id(BashPanel *panel)
{
    g_clear_pointer(&panel->current_id, g_free);
}

static void on_run_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    BashPanel *panel = user_data;
    if (!panel || panel->running || !panel->send_fn)
        return;
    const char *cmd = gtk_editable_get_text(GTK_EDITABLE(panel->entry));
    if (!cmd || !*cmd)
        return;
    gboolean exclude = gtk_check_button_get_active(
        GTK_CHECK_BUTTON(panel->exclude_check));
    char *id = panel->send_fn(cmd, exclude, panel->user_data);
    if (!id) {
        gtk_label_set_text(GTK_LABEL(panel->status_label),
                           tr("发送失败（进程不可用或队列已满）"));
        return;
    }

    bash_panel_clear_current_id(panel);
    panel->current_id = id;
    panel->received_output = FALSE;
    panel->start_us = g_get_monotonic_time();
    bash_panel_set_running_ui(panel, TRUE);
    gtk_label_set_text(GTK_LABEL(panel->status_label), tr("运行中…"));

    GString *line = g_string_new(NULL);
    g_string_append_printf(line, "\n$ %s\n", cmd);
    bash_panel_append_text(panel, line->str, line->len);
    g_string_free(line, TRUE);
    gtk_editable_set_text(GTK_EDITABLE(panel->entry), "");
}

static void on_entry_activate(GtkEntry *entry, gpointer user_data)
{
    (void)entry;
    on_run_clicked(NULL, user_data);
}

static void on_abort_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    BashPanel *panel = user_data;
    if (!panel || !panel->running || !panel->abort_fn)
        return;
    gtk_label_set_text(GTK_LABEL(panel->status_label), tr("正在中止…"));
    panel->abort_fn(panel->user_data);
}

static void on_header_toggled(GtkToggleButton *toggle, gpointer user_data)
{
    BashPanel *panel = user_data;
    gboolean active = gtk_toggle_button_get_active(toggle);
    if (panel->body)
        gtk_widget_set_visible(panel->body, active);
}

BashPanel *bash_panel_new(BashPanelSendFn send_fn, BashPanelAbortFn abort_fn,
                          gpointer user_data)
{
    BashPanel *panel = g_new0(BashPanel, 1);
    panel->send_fn = send_fn;
    panel->abort_fn = abort_fn;
    panel->user_data = user_data;
    panel->pending_bytes = g_string_new(NULL);

    panel->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(panel->root, "ada-bash-panel");
    gtk_widget_set_margin_top(panel->root, 4);

    GtkWidget *header = gtk_toggle_button_new();
    gtk_widget_add_css_class(header, "flat");
    gtk_widget_add_css_class(header, "ada-bash-header");
    GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    gtk_box_append(GTK_BOX(hbox), ada_icon_new("tool", 14));
    gtk_box_append(GTK_BOX(hbox), gtk_label_new(tr("bash 工具")));
    gtk_button_set_child(GTK_BUTTON(header), hbox);
    g_signal_connect(header, "toggled",
                     G_CALLBACK(on_header_toggled), panel);
    gtk_box_append(GTK_BOX(panel->root), header);

    panel->body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_visible(panel->body, FALSE);

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    panel->entry = gtk_entry_new();
    gtk_widget_set_hexpand(panel->entry, TRUE);
    gtk_entry_set_placeholder_text(GTK_ENTRY(panel->entry),
                                   tr("输入 bash 命令…"));
    g_signal_connect(panel->entry, "activate",
                     G_CALLBACK(on_entry_activate), panel);
    gtk_box_append(GTK_BOX(row), panel->entry);

    panel->exclude_check = gtk_check_button_new_with_label(
        tr("排除出上下文"));
    gtk_widget_set_tooltip_text(panel->exclude_check,
        tr("excludeFromContext：命令输出存入会话但不加入模型上下文"));
    gtk_box_append(GTK_BOX(row), panel->exclude_check);

    panel->run_button = gtk_button_new_with_label(tr("运行"));
    g_signal_connect(panel->run_button, "clicked",
                     G_CALLBACK(on_run_clicked), panel);
    gtk_box_append(GTK_BOX(row), panel->run_button);

    panel->abort_button = ada_icon_button_new("stop", tr("中止 bash"));
    gtk_widget_set_sensitive(panel->abort_button, FALSE);
    g_signal_connect(panel->abort_button, "clicked",
                     G_CALLBACK(on_abort_clicked), panel);
    gtk_box_append(GTK_BOX(row), panel->abort_button);
    gtk_box_append(GTK_BOX(panel->body), row);

    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(scroll, -1, 130);
    panel->output_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(panel->output_view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(panel->output_view), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(panel->output_view),
                                GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(panel->output_view), 6);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(panel->output_view), 4);
    gtk_widget_add_css_class(panel->output_view, "monospace");
    gtk_widget_add_css_class(panel->output_view, "ada-bash-output");
    panel->output_buffer =
        gtk_text_view_get_buffer(GTK_TEXT_VIEW(panel->output_view));
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll),
                                  panel->output_view);
    gtk_box_append(GTK_BOX(panel->body), scroll);

    panel->status_label = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(panel->status_label), 0.0f);
    gtk_widget_add_css_class(panel->status_label, "dim-label");
    gtk_widget_add_css_class(panel->status_label, "ada-session-meta");
    gtk_box_append(GTK_BOX(panel->body), panel->status_label);

    gtk_box_append(GTK_BOX(panel->root), panel->body);
    return panel;
}

GtkWidget *bash_panel_widget(BashPanel *panel)
{
    return panel ? panel->root : NULL;
}

void bash_panel_destroy(BashPanel *panel)
{
    if (!panel)
        return;
    bash_panel_clear_current_id(panel);
    if (panel->pending_bytes)
        g_string_free(panel->pending_bytes, TRUE);
    g_free(panel);
}

void bash_panel_reset(BashPanel *panel)
{
    if (!panel)
        return;
    bash_panel_set_running_ui(panel, FALSE);
    bash_panel_clear_current_id(panel);
    panel->received_output = FALSE;
    g_string_truncate(panel->pending_bytes, 0);
    panel->ansi_state = 0;
    if (panel->status_label)
        gtk_label_set_text(GTK_LABEL(panel->status_label), "");
}

void bash_panel_handle_update(BashPanel *panel, const char *id,
                              const char *delta)
{
    if (!panel || !panel->running || !panel->current_id || !delta)
        return;
    if (id && g_strcmp0(id, panel->current_id) != 0)
        return;
    panel->received_output = TRUE;
    bash_panel_feed(panel, delta, strlen(delta), FALSE);
}

void bash_panel_handle_response(BashPanel *panel, const char *id,
                                gboolean success, const char *error,
                                JsonNode *data)
{
    if (!panel)
        return;
    if (id && panel->current_id && g_strcmp0(id, panel->current_id) != 0)
        return;

    bash_panel_feed(panel, NULL, 0, TRUE);

    gboolean cancelled = FALSE;
    gint64 exit_code = -1;
    gboolean truncated = FALSE;
    const char *full_path = NULL;
    const char *output = NULL;

    if (success && data && JSON_NODE_TYPE(data) == JSON_NODE_OBJECT) {
        JsonObject *o = json_node_get_object(data);
        cancelled = pi_json_obj_get_bool(o, "cancelled", FALSE);
        exit_code = pi_json_obj_get_int(o, "exitCode", -1);
        truncated = pi_json_obj_get_bool(o, "truncated", FALSE);
        full_path = pi_json_obj_get_string(o, "fullOutputPath");
        output = pi_json_obj_get_string(o, "output");
    }

    if (success && !panel->received_output && output && *output)
        bash_panel_feed(panel, output, strlen(output), TRUE);

    gint64 elapsed_ms = panel->start_us > 0
        ? (g_get_monotonic_time() - panel->start_us) / 1000 : 0;

    GString *status = g_string_new(NULL);
    if (!success) {
        g_string_append(status, "[");
        g_string_append(status, tr("失败"));
        if (error && *error) {
            g_string_append(status, ": ");
            g_string_append(status, error);
        }
        g_string_append(status, "]");
    } else if (cancelled) {
        g_string_append_printf(status, "[%s]", tr("已中止"));
    } else {
        g_string_append_printf(status, "[%s %" G_GINT64_FORMAT " · %" G_GINT64_FORMAT "ms]",
                               tr("退出码"), exit_code, elapsed_ms);
        if (truncated) {
            g_string_append_printf(status, " [%s", tr("输出已截断"));
            if (full_path && *full_path)
                g_string_append_printf(status, ": %s", full_path);
            g_string_append(status, "]");
        }
    }

    bash_panel_feed(panel, "\n", 1, FALSE);
    bash_panel_feed(panel, status->str, status->len, FALSE);
    bash_panel_feed(panel, "\n", 1, FALSE);

    if (panel->status_label) {
        if (!success)
            gtk_label_set_text(GTK_LABEL(panel->status_label), tr("失败"));
        else if (cancelled)
            gtk_label_set_text(GTK_LABEL(panel->status_label), tr("已中止"));
        else
            gtk_label_set_text(GTK_LABEL(panel->status_label), tr("完成"));
    }

    g_string_free(status, TRUE);
    bash_panel_clear_current_id(panel);
    panel->received_output = FALSE;
    bash_panel_set_running_ui(panel, FALSE);
}
