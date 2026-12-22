#include <gtk/gtk.h>
#include <string.h>
#include <stdarg.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>

#include "pi_core/client.h"
#include "pi_core/json_util.h"
#include "config.h"
#include "session_store.h"
#include "session_history.h"
#include "attachments.h"
#include "pi_cli.h"
#include "i18n.h"
#include "ui/extension_ui.h"
#include "ui/icons.h"
#include "ui/markdown_view.h"
#include "ui/bash_panel.h"

/* Bound the number of live bubble widgets in a tab and the number of history
 * items materialised into widgets. Each label/markdown bubble carries a Pango
 * layout whose memory is roughly proportional to its text, so without a cap a
 * long-running agent session can grow into hundreds of MB. */
#define CHAT_MAX_BUBBLES 350u
#define HISTORY_MAX_LOADED 300u
#define HISTORY_NOTICE_TEXT T("仅显示最近 300 条消息，更早记录已省略", \
                              "Showing only the latest 300 messages; older items are omitted")

typedef struct {
    char *id;
    char *provider;
    char *name;
} ModelInfo;

struct ClipboardWatch;
struct App;
typedef struct Shared Shared;

typedef struct {
    char *root;
    guint seq;
    struct App *app;
} SessionScanJob;

typedef struct App {
    struct Shared *sh;
    guint tab_id;
    GtkWidget *page;
    GtkWidget *tab_header;
    GtkWidget *tab_title_label;
    gboolean closing;

    GtkLabel *status_label;
    GtkDropDown *model_dropdown;
    GtkDropDown *thinking_dropdown;
    GtkCheckButton *auto_compact_check;
    GtkCheckButton *auto_retry_check;
    GtkLabel *stats_label;
    GtkLabel *notice_label;
    guint notice_timeout_id;
    GtkWidget *chat_box;
    GString *sys_line;
    GtkWidget *stream_bubble;
    GtkWidget *stream_thinking_expander;
    GtkWidget *stream_thinking_label;
    GtkWidget *stream_text_label;
    GtkTextView *input_view;
    GtkWidget *input_placeholder;
    GtkButton *send_button;
    GtkButton *stop_button;
    GtkWidget *cwd_button;
    GtkWidget *cwd_button_label;
    GtkButton *attach_button;
    GtkScrolledWindow *chat_scroll;
    GtkWidget *main_toolbar;
    GtkWidget *conversation_box;
    gboolean session_active;
    char *current_cwd;

    /* Lazy, read-only history view of the current session JSONL file. */
    AdaHistoryCursor *history_cursor;
    gboolean history_limit_reached;
    gboolean history_suppress_top_load;
    guint history_ready_timeout;
    gboolean prepend_pending;
    double prepend_last_upper;
    guint prepend_timeout;
    guint scroll_retry_count;
    guint scroll_stable_ticks;
    double scroll_last_target;
    char *view_session_path;
    guint session_generation;
    gboolean switch_syncing;
    char *switch_prev_path;
    char *switch_prev_cwd;

    /* Attachments */
    GPtrArray *attachments;
    GPtrArray *attach_chips;
    GtkWidget *attach_box;

    /* Clipboard paste popover (per tab) */
    GtkWidget *paste_popover;
    GtkWidget *paste_button;

    PiClient *client;
    PiSessionState *state;
    BashPanel *bash_panel;

    GPtrArray *models;
    gboolean populating_models;
    GPtrArray *thinking_levels;
    gboolean populating_thinking;
    gboolean populating_checks;
    GPtrArray *command_names;
    GString *stats_text;
    char *pending_thinking_level;
    gboolean assistant_live;
    gboolean process_exited;

    GString *transcript;
    guint refresh_id;
    guint scroll_id;
    GString *session_file;
    char **pi_argv;
    GtkButton *restart_button;
    ExtensionUi *ext_ui;
    char *ext_status_text;

    GPtrArray *input_history;
    int history_pos;
    char *history_draft;
    double pan_start_val;
    gboolean stick_bottom;
} App;

struct Shared {
    GtkApplication *gtk_app;
    GtkWindow *window;
    AdaConfig config;
    GtkCssProvider *css_provider;
    int font_size;
    gboolean exiting;

    /* Session sidebar */
    GtkListBox *session_list;
    GtkEditable *session_search;
    GPtrArray *sessions;
    guint sessions_scan_seq;
    gboolean sessions_scan_running;
    gboolean sessions_scan_pending;
    GSList *scan_jobs;
    guint session_search_timeout;
    char *pending_rename_path;
    char *pending_rename_name;
    gboolean pending_rename_sent;
    char *pending_fork_delete_path;

    /* Clipboard history (global) */
    GPtrArray *clipboard_history;
    struct ClipboardWatch *clip_watch;
    guint paste_target_id;

    /* Async operations / transient windows owned by the main window */
    GSList *async_ctxs;
    GPtrArray *child_windows;

    /* Plugin manager */
    GtkWindow *plugin_window;
    GtkListBox *plugin_list;
    GtkTextView *plugin_output;
    GtkEntry *plugin_install_entry;
    GtkCheckButton *plugin_local_check;
    gboolean plugin_busy;
    gboolean plugin_restart_pending;
    AdaPiCliJob *plugin_job;

    GtkWidget *empty_placeholder;
    GtkWidget *notebook;
    GPtrArray *tabs;
    App *active_tab;
    App *shell;
    guint next_tab_id;
    char *resolved_pi_path;
};

struct ClipboardWatch {
    App *app;
    GCancellable *cancel;
    guint pending_reads;
    gboolean destroyed;
    GdkClipboard *clipboard;
    gulong changed_handler_id;
};

static void clip_watch_maybe_free(struct ClipboardWatch *w)
{
    if (!w || !w->destroyed || w->pending_reads > 0)
        return;
    if (w->cancel) {
        g_object_unref(w->cancel);
        w->cancel = NULL;
    }
    if (w->clipboard) {
        g_object_unref(w->clipboard);
        w->clipboard = NULL;
    }
    g_free(w);
}

/* Token used by async callbacks that outlive the main window. The context is
 * registered in app->sh->async_ctxs; on_window_destroy nulls ctx->app so a late
 * callback can never dereference the freed App. */
typedef struct {
    App *app;
    GSList *link;
} AsyncCtx;

static void async_ctx_init(App *app, AsyncCtx *ctx)
{
    ctx->app = app;
    ctx->link = NULL;
    if (app) {
        app->sh->async_ctxs = g_slist_prepend(app->sh->async_ctxs, ctx);
        ctx->link = app->sh->async_ctxs;
    }
}

static AsyncCtx *async_ctx_new(App *app)
{
    AsyncCtx *ctx = g_new0(AsyncCtx, 1);
    async_ctx_init(app, ctx);
    return ctx;
}

/* Detach from the App list and return the App pointer (NULL if the main
 * window was destroyed in the meantime). Does not free ctx. */
static App *async_ctx_detach(AsyncCtx *ctx)
{
    if (!ctx)
        return NULL;
    App *app = ctx->app;
    if (app && ctx->link)
        app->sh->async_ctxs = g_slist_delete_link(app->sh->async_ctxs, ctx->link);
    ctx->app = NULL;
    ctx->link = NULL;
    return app;
}

static void on_child_window_destroy(GtkWidget *widget, gpointer user_data)
{
    App *app = user_data;
    if (!app || !app->sh->child_windows)
        return;
    for (guint i = 0; i < app->sh->child_windows->len; i++) {
        if (g_ptr_array_index(app->sh->child_windows, i) == widget) {
            g_ptr_array_remove_index(app->sh->child_windows, i);
            break;
        }
    }
}

static void track_child_window(App *app, GtkWindow *win)
{
    if (!app || !win)
        return;
    if (!app->sh->child_windows)
        app->sh->child_windows = g_ptr_array_new();
    g_ptr_array_add(app->sh->child_windows, win);
    g_signal_connect(win, "destroy", G_CALLBACK(on_child_window_destroy), app);
}

static gint64 ada_perf_now_ms(void)
{
    return g_get_monotonic_time() / 1000;
}

static void ada_perf_log(const char *tag, gint64 start_ms)
{
    if (g_getenv("ADA_PERF"))
        g_printerr("ADA_PERF: %s %" G_GINT64_FORMAT "ms\n", tag,
                   ada_perf_now_ms() - start_ms);
}


static void model_info_free(gpointer p)
{
    ModelInfo *m = p;
    if (!m)
        return;
    g_free(m->id);
    g_free(m->provider);
    g_free(m->name);
    g_free(m);
}

static void schedule_refresh(App *app);
static void on_send_clicked(GtkButton *button, gpointer user_data);
static void sync_thinking_dropdown(App *app);
static void sync_state_checks(App *app);
static void request_session_stats(App *app);
static void request_commands(App *app);
static void request_thinking_levels(App *app);
static void on_state_resp(gboolean success, const char *command, const char *error, JsonNode *data, gpointer user_data);
static void on_thinking_levels_resp(gboolean success, const char *command, const char *error, JsonNode *data, gpointer user_data);
static void set_config_string(char **dst, const char *src);
static void sessions_reload(App *app);
static void rebuild_session_list(App *app);
static void apply_pending_rename(App *app);
static void switch_to_session(App *app, const AdaSessionInfo *info);
static gboolean session_cwd_is_missing(const AdaSessionInfo *info);
static void show_missing_cwd_dialog(App *app, const AdaSessionInfo *info);
static void present_delete_session_dialog(App *app, const AdaSessionInfo *info);
static void present_rename_session_dialog(App *app, const AdaSessionInfo *info);
static void on_session_row_right_pressed(GtkGestureClick *gesture, int n_press,
                                         double x, double y, gpointer user_data);
static void fork_choose_dir(App *app, const char *old_path, gboolean delete_old);
static void fork_session_to_dir(App *app, const char *old_path,
                                const char *target_cwd, gboolean delete_old,
                                const char *action_label);
static void update_cwd_button(App *app);
static void set_session_active(App *app, gboolean active);
static void on_new_dir_chosen(GObject *source, GAsyncResult *res,
                              gpointer user_data);
static void rollback_switch_view(App *app, guint generation);
static void clear_attachments(App *app);
static void chat_clear(App *app);
static GtkWidget *chat_add_assistant_bubble(App *app, const char *text,
                                            const char *thinking,
                                            GtkWidget **out_exp,
                                            GtkWidget **out_think_lbl,
                                            GtkWidget **out_text_lbl);
static GtkWidget *chat_add_simple_bubble(App *app, int role, const char *text);
static void chat_finish_assistant(App *app, const char *text,
                                  const char *thinking);
static void chat_commit_stream(App *app);
static void transcript_log(App *app, const char *text);
static void chat_scroll_to_bottom_later(App *app);
enum { CHAT_ROLE_USER = 0, CHAT_ROLE_ASSISTANT, CHAT_ROLE_SYSTEM };
static void on_attach_clicked(GtkButton *button, gpointer user_data);
static void on_rename_session_resp(gboolean success, const char *command,
                                   const char *error, JsonNode *data,
                                   gpointer user_data);
static void stop_pi_client(App *app);
static App *tab_find_by_session_path(App *app, const char *path);
static App *tab_find_by_id(App *app, guint id);
static App *tab_create(App *app);
static void tab_close(App *app);
static void tab_cleanup(App *app);
static void tab_update_title(App *app);
static void tab_activate(App *app);
static void sync_active_tab(App *app);
static void update_empty_state(App *app);
static void open_session_in_tab(App *app, const AdaSessionInfo *info);
static void restart_pi_process(App *app, const char *session_file,
                               const char *cwd);
static void update_session_meta(App *app);
static void show_error_line(App *app, const char *prefix, const char *error);

/* Removes terminal escape sequences (ANSI CSI/OSC etc.) and control chars
 * from text that may come from PI extensions, so labels display cleanly. */
static char *sanitize_console_text(const char *input)
{
    if (!input)
        return NULL;
    GString *out = g_string_new(NULL);
    const unsigned char *p = (const unsigned char *)input;
    while (*p) {
        if (*p == 0x1b) {
            p++;
            if (*p == '[') {
                p++;
                while (*p && !(*p >= 0x40 && *p <= 0x7e))
                    p++;
                if (*p)
                    p++;
                continue;
            }
            if (*p == ']') {
                p++;
                while (*p && *p != 0x07 &&
                       !(*p == 0x1b && p[1] == '\\'))
                    p++;
                if (*p == 0x07)
                    p++;
                else if (*p == 0x1b && p[1] == '\\')
                    p += 2;
                continue;
            }
            if (*p == '(' || *p == ')' || *p == '*' || *p == '+') {
                p++;
                if (*p)
                    p++;
                continue;
            }
            if (*p)
                p++;
            continue;
        }
        if (p[0] == 0xC2 && p[1] == 0x9B) {
            p += 2;
            while (*p && !(*p >= 0x40 && *p <= 0x7e))
                p++;
            if (*p)
                p++;
            continue;
        }
        if (*p < 0x20 || *p == 0x7f) {
            if (*p == '\n' || *p == '\t' || *p == '\r')
                g_string_append_c(out, ' ');
            p++;
            continue;
        }
        g_string_append_c(out, (char)*p++);
    }
    char *res = g_string_free(out, FALSE);
    if (!g_utf8_validate(res, -1, NULL)) {
        char *valid = g_utf8_make_valid(res, -1);
        g_free(res);
        return valid;
    }
    return res;
}

static void append_utf8_truncated(GString *dst, const char *src,
                                  gsize max_bytes)
{
    if (!src)
        return;
    gsize len = strlen(src);
    if (len <= max_bytes) {
        g_string_append(dst, src);
        return;
    }
    gsize cut = max_bytes;
    while (cut > 0 && (((unsigned char)src[cut]) & 0xC0) == 0x80)
        cut--;
    g_string_append_len(dst, src, (gssize)cut);
    g_string_append(dst, "…");
}

static void show_notice(App *app, const char *text, gboolean is_error);
static gboolean dialog_was_cancelled(const GError *err);
static void free_pi_argv(char **argv);
static char **build_pi_argv(App *app, const char *session_file);
static gboolean start_pi_client(App *app);
static void append_transcript(App *app, const char *text);
static void append_truncated(App *app, const char *text, gsize max_bytes);
static gboolean start_pi_client(App *app);


static char *extract_text_content(JsonObject *message)
{
    GString *out = g_string_new(NULL);
    if (!message)
        return g_string_free(out, FALSE);
    JsonNode *cn = json_object_has_member(message, "content")
        ? json_object_get_member(message, "content") : NULL;
    if (!cn)
        return g_string_free(out, FALSE);
    if (JSON_NODE_TYPE(cn) == JSON_NODE_VALUE &&
        json_node_get_value_type(cn) == G_TYPE_STRING) {
        const char *s = json_node_get_string(cn);
        if (s)
            g_string_append(out, s);
        return g_string_free(out, FALSE);
    }
    if (JSON_NODE_TYPE(cn) != JSON_NODE_ARRAY)
        return g_string_free(out, FALSE);
    JsonArray *arr = json_node_get_array(cn);
    guint n = json_array_get_length(arr);
    for (guint i = 0; i < n; i++) {
        JsonNode *item = json_array_get_element(arr, i);
        if (!item || JSON_NODE_TYPE(item) != JSON_NODE_OBJECT)
            continue;
        JsonObject *bo = json_node_get_object(item);
        const char *type = pi_json_obj_get_string(bo, "type");
        const char *text = pi_json_obj_get_string(bo, "text");
        if (g_strcmp0(type, "text") == 0 && text) {
            if (out->len > 0)
                g_string_append(out, "\n");
            g_string_append(out, text);
        }
    }
    return g_string_free(out, FALSE);
}

static char *extract_thinking_content(JsonObject *message)
{
    GString *out = g_string_new(NULL);
    if (!message)
        return g_string_free(out, FALSE);
    JsonNode *cn = json_object_has_member(message, "content")
        ? json_object_get_member(message, "content") : NULL;
    if (!cn || JSON_NODE_TYPE(cn) != JSON_NODE_ARRAY)
        return g_string_free(out, FALSE);
    JsonArray *arr = json_node_get_array(cn);
    guint n = json_array_get_length(arr);
    for (guint i = 0; i < n; i++) {
        JsonNode *item = json_array_get_element(arr, i);
        if (!item || JSON_NODE_TYPE(item) != JSON_NODE_OBJECT)
            continue;
        JsonObject *bo = json_node_get_object(item);
        const char *type = pi_json_obj_get_string(bo, "type");
        const char *thinking = pi_json_obj_get_string(bo, "thinking");
        if (g_strcmp0(type, "thinking") == 0 && thinking) {
            if (out->len > 0)
                g_string_append(out, "\n");
            g_string_append(out, thinking);
        }
    }
    return g_string_free(out, FALSE);
}

#define TRANSCRIPT_MAX_BYTES (512u * 1024u)

static void transcript_log(App *app, const char *text)
{
    if (!text || !*text)
        return;
    g_string_append(app->transcript, text);
    if (app->transcript->len > TRANSCRIPT_MAX_BYTES) {
        gsize excess = app->transcript->len - TRANSCRIPT_MAX_BYTES;
        char *nl = memchr(app->transcript->str + excess, '\n',
                          app->transcript->len - excess);
        gsize cut = nl ? (gsize)(nl - app->transcript->str) + 1 : excess;
        g_string_erase(app->transcript, 0, (gssize)cut);
    }
}

static void set_label_text_if_changed(GtkWidget *label, const char *text)
{
    if (!label)
        return;
    const char *old = gtk_label_get_text(GTK_LABEL(label));
    if (g_strcmp0(old, text ? text : "") != 0)
        gtk_label_set_text(GTK_LABEL(label), text ? text : "");
}

static GtkWidget *make_chat_label(const char *text, gboolean selectable)
{
    GtkWidget *label = gtk_label_new(text ? text : "");
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 90);
    gtk_label_set_selectable(GTK_LABEL(label), selectable);
    /* Selectable labels are focusable by default and grabbing focus on click
     * makes GtkScrolledWindow auto-scroll to reveal the (tall) label, which
     * jumps the view. Mouse selection still works without focus. */
    if (selectable)
        gtk_widget_set_focusable(label, FALSE);
    gtk_widget_set_hexpand(label, FALSE);
    return label;
}

static gboolean markdown_link_activate(const char *uri, gpointer user_data)
{
    App *app = user_data;
    if (!uri || !*uri || !app || app->sh->exiting)
        return FALSE;
    if (g_ascii_strncasecmp(uri, "http://", 7) == 0 ||
        g_ascii_strncasecmp(uri, "https://", 8) == 0 ||
        g_ascii_strncasecmp(uri, "mailto:", 7) == 0) {
        GError *err = NULL;
        if (!g_app_info_launch_default_for_uri(uri, NULL, &err))
            show_error_line(app, tr("打开链接"),
                            err ? err->message : tr("无法打开链接"));
        g_clear_error(&err);
    }
    return TRUE;
}

static GtkWidget *make_markdown_view(App *app, const char *text)
{
    return markdown_view_new(text, markdown_link_activate, app);
}

static GtkWidget *build_simple_bubble(App *app, int role, const char *text)
{
    if (!text || !*text)
        return NULL;
    GtkWidget *bubble = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    gtk_widget_add_css_class(bubble, "ada-bubble");
    switch (role) {
    case CHAT_ROLE_USER:
        gtk_widget_add_css_class(bubble, "ada-bubble-user");
        gtk_widget_set_halign(bubble, GTK_ALIGN_END);
        break;
    case CHAT_ROLE_SYSTEM:
        gtk_widget_add_css_class(bubble, "ada-bubble-system");
        gtk_widget_set_halign(bubble, GTK_ALIGN_START);
        break;
    default:
        gtk_widget_add_css_class(bubble, "ada-bubble-assistant");
        gtk_widget_set_halign(bubble, GTK_ALIGN_START);
        break;
    }
    gtk_widget_set_margin_top(bubble, 3);
    gtk_widget_set_margin_bottom(bubble, 3);
    gtk_widget_set_margin_start(bubble, 10);
    gtk_widget_set_margin_end(bubble, 10);
    const char *role_name = role == CHAT_ROLE_USER ? tr("你") :
                            role == CHAT_ROLE_SYSTEM ? tr("系统") : "PI";
    GtkWidget *role_lbl = gtk_label_new(role_name);
    gtk_label_set_xalign(GTK_LABEL(role_lbl), 0.0f);
    gtk_widget_add_css_class(role_lbl, "ada-bubble-role");
    gtk_box_append(GTK_BOX(bubble), role_lbl);
    GtkWidget *content;
    if (role == CHAT_ROLE_USER)
        content = make_markdown_view(app, text);
    else
        content = make_chat_label(text, TRUE);
    gtk_box_append(GTK_BOX(bubble), content);
    return bubble;
}

/* Build the one-line collapsed summary: "<role> <first line>…". */
static char *tool_summary_line(ToolPhase phase, const char *text)
{
    const char *role_name = phase == TOOL_PHASE_RUN ? tr("工具")
                          : tr("工具结果");
    GString *s = g_string_new(role_name);
    g_string_append_c(s, ' ');

    const char *nl = strchr(text, '\n');
    gsize line_len = nl ? (gsize)(nl - text) : strlen(text);
    while (line_len > 0 && text[line_len - 1] == '\r')
        line_len--;
    g_string_append_len(s, text, (gssize)line_len);
    if (nl)
        g_string_append(s, "…");
    return g_string_free(s, FALSE);
}

/* Tool/thinking expanders start collapsed. Do not create the full content
 * label until the user actually expands one, and tear it down again when
 * collapsed: expanding a multi-megabyte tool result otherwise creates a large
 * Pango layout that stays alive for the rest of the session. */
enum { EXPANDER_CONTENT_TOOL = 0, EXPANDER_CONTENT_THINKING = 1 };

static void expander_sync_content(GtkExpander *expander)
{
    gboolean active = GPOINTER_TO_INT(
        g_object_get_data(G_OBJECT(expander), "ada-content-active"));
    if (gtk_expander_get_expanded(expander)) {
        if (active)
            return;
        const char *text = g_object_get_data(G_OBJECT(expander), "ada-full-text");
        GtkWidget *label = make_chat_label(text ? text : "", TRUE);
        int kind = GPOINTER_TO_INT(
            g_object_get_data(G_OBJECT(expander), "ada-content-kind"));
        if (kind == EXPANDER_CONTENT_THINKING) {
            gtk_widget_add_css_class(label, "ada-thinking-text");
            gtk_widget_set_margin_start(label, 6);
        }
        gtk_expander_set_child(expander, label);
        g_object_set_data(G_OBJECT(expander), "ada-content-active",
                          GINT_TO_POINTER(1));
    } else if (active) {
        gtk_expander_set_child(expander, gtk_label_new(""));
        g_object_set_data(G_OBJECT(expander), "ada-content-active", NULL);
    }
}

static void on_expander_expanded(GObject *obj, GParamSpec *pspec,
                                 gpointer user_data)
{
    (void)pspec;
    (void)user_data;
    expander_sync_content(GTK_EXPANDER(obj));
}

static void expander_set_lazy_text(GtkWidget *expander, const char *text,
                                   int kind)
{
    g_object_set_data_full(G_OBJECT(expander), "ada-full-text",
                           g_strdup(text ? text : ""), g_free);
    g_object_set_data(G_OBJECT(expander), "ada-content-kind",
                      GINT_TO_POINTER(kind));
    gtk_expander_set_child(GTK_EXPANDER(expander), gtk_label_new(""));
    g_signal_connect(expander, "notify::expanded",
                     G_CALLBACK(on_expander_expanded), NULL);
}

static guint chat_child_count(App *app)
{
    guint n = 0;
    if (!app || !app->chat_box)
        return 0;
    for (GtkWidget *child = gtk_widget_get_first_child(app->chat_box);
         child; child = gtk_widget_get_next_sibling(child))
        n++;
    return n;
}

static void chat_enforce_limit(App *app)
{
    if (!app || !app->chat_box)
        return;
    while (chat_child_count(app) > CHAT_MAX_BUBBLES) {
        GtkWidget *oldest = gtk_widget_get_first_child(app->chat_box);
        if (!oldest)
            break;
        gtk_box_remove(GTK_BOX(app->chat_box), oldest);
    }
}

static GtkWidget *build_tool_bubble(ToolPhase phase, const char *text)
{
    if (!text || !*text)
        return NULL;
    GtkWidget *bubble = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    gtk_widget_add_css_class(bubble, "ada-bubble");
    gtk_widget_add_css_class(bubble, "ada-bubble-tool");
    if (phase == TOOL_PHASE_RUN)
        gtk_widget_add_css_class(bubble, "ada-bubble-tool-run");
    else if (phase == TOOL_PHASE_RESULT_ERROR)
        gtk_widget_add_css_class(bubble, "ada-bubble-tool-error");
    else
        gtk_widget_add_css_class(bubble, "ada-bubble-tool-result");
    gtk_widget_set_halign(bubble, GTK_ALIGN_START);
    gtk_widget_set_margin_top(bubble, 3);
    gtk_widget_set_margin_bottom(bubble, 3);
    gtk_widget_set_margin_start(bubble, 10);
    gtk_widget_set_margin_end(bubble, 10);

    /* Collapsed to one line by default; click to expand the full content. */
    char *summary = tool_summary_line(phase, text);
    GtkWidget *expander = gtk_expander_new(NULL);
    GtkWidget *summary_lbl = gtk_label_new(summary);
    g_free(summary);
    gtk_label_set_xalign(GTK_LABEL(summary_lbl), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(summary_lbl), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(summary_lbl), 90);
    gtk_widget_set_hexpand(summary_lbl, FALSE);
    gtk_expander_set_label_widget(GTK_EXPANDER(expander), summary_lbl);
    gtk_expander_set_expanded(GTK_EXPANDER(expander), FALSE);
    gtk_widget_add_css_class(expander, "ada-tool-expander");
    expander_set_lazy_text(expander, text, EXPANDER_CONTENT_TOOL);
    gtk_box_append(GTK_BOX(bubble), expander);
    return bubble;
}

static GtkWidget *chat_add_tool_bubble(App *app, ToolPhase phase,
                                       const char *text)
{
    if (!app->chat_box)
        return NULL;
    GtkWidget *bubble = build_tool_bubble(phase, text);
    if (!bubble)
        return NULL;
    gtk_box_append(GTK_BOX(app->chat_box), bubble);
    chat_enforce_limit(app);
    return bubble;
}

static GtkWidget *chat_add_simple_bubble(App *app, int role, const char *text)
{
    if (!app->chat_box)
        return NULL;
    GtkWidget *bubble = build_simple_bubble(app, role, text);
    if (!bubble)
        return NULL;
    gtk_box_append(GTK_BOX(app->chat_box), bubble);
    chat_enforce_limit(app);
    return bubble;
}

static GtkWidget *build_assistant_bubble(App *app, const char *text,
                                         const char *thinking,
                                         GtkWidget **out_exp,
                                         GtkWidget **out_think_lbl,
                                         GtkWidget **out_text_lbl)
{
    GtkWidget *bubble = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(bubble, "ada-bubble");
    gtk_widget_add_css_class(bubble, "ada-bubble-assistant");
    gtk_widget_set_halign(bubble, GTK_ALIGN_START);
    gtk_widget_set_margin_top(bubble, 3);
    gtk_widget_set_margin_bottom(bubble, 3);
    gtk_widget_set_margin_start(bubble, 10);
    gtk_widget_set_margin_end(bubble, 10);

    GtkWidget *role_lbl = gtk_label_new("PI");
    gtk_label_set_xalign(GTK_LABEL(role_lbl), 0.0f);
    gtk_widget_add_css_class(role_lbl, "ada-bubble-role");
    gtk_box_append(GTK_BOX(bubble), role_lbl);

    GtkWidget *expander = gtk_expander_new(tr("思考过程"));
    gtk_widget_add_css_class(expander, "ada-thinking-expander");
    GtkWidget *think_lbl = NULL;
    if (out_think_lbl) {
        /* Streaming bubble: keep the label eager so refresh_cb can update it. */
        think_lbl = make_chat_label(thinking ? thinking : "", TRUE);
        gtk_label_set_wrap(GTK_LABEL(think_lbl), TRUE);
        gtk_widget_add_css_class(think_lbl, "ada-thinking-text");
        gtk_widget_set_margin_start(think_lbl, 6);
        gtk_expander_set_child(GTK_EXPANDER(expander), think_lbl);
    } else {
        expander_set_lazy_text(expander, thinking ? thinking : "",
                               EXPANDER_CONTENT_THINKING);
    }
    gtk_expander_set_expanded(GTK_EXPANDER(expander), FALSE);
    gboolean has_thinking = thinking && *thinking;
    gtk_widget_set_visible(expander, has_thinking);
    gtk_box_append(GTK_BOX(bubble), expander);

    GtkWidget *text_view = make_markdown_view(app, text ? text : "");
    gboolean has_text = text && *text;
    gtk_widget_set_visible(text_view, has_text);
    gtk_box_append(GTK_BOX(bubble), text_view);

    if (out_exp)
        *out_exp = expander;
    if (out_think_lbl)
        *out_think_lbl = think_lbl;
    if (out_text_lbl)
        *out_text_lbl = text_view;
    return bubble;
}

static GtkWidget *chat_add_assistant_bubble(App *app, const char *text,
                                            const char *thinking,
                                            GtkWidget **out_exp,
                                            GtkWidget **out_think_lbl,
                                            GtkWidget **out_text_lbl)
{
    if (!app->chat_box)
        return NULL;
    GtkWidget *bubble = build_assistant_bubble(app, text, thinking, out_exp,
                                               out_think_lbl, out_text_lbl);
    gtk_box_append(GTK_BOX(app->chat_box), bubble);
    chat_enforce_limit(app);
    return bubble;
}

static void chat_commit_stream(App *app)
{
    app->stream_bubble = NULL;
    app->stream_thinking_expander = NULL;
    app->stream_thinking_label = NULL;
    app->stream_text_label = NULL;
}

static void chat_finish_assistant(App *app, const char *text,
                                  const char *thinking)
{
    if (!app->chat_box)
        return;
    gboolean has_text = text && *text;
    gboolean has_thinking = thinking && *thinking;
    if (!app->stream_bubble) {
        if (has_text || has_thinking)
            chat_add_assistant_bubble(app, text, thinking, NULL, NULL, NULL);
        return;
    }
    if (!has_text && !has_thinking) {
        if (app->stream_bubble)
            gtk_box_remove(GTK_BOX(app->chat_box), app->stream_bubble);
        chat_commit_stream(app);
        return;
    }
    if (app->stream_thinking_expander) {
        if (app->stream_thinking_label)
            set_label_text_if_changed(app->stream_thinking_label, thinking);
        gtk_widget_set_visible(app->stream_thinking_expander, has_thinking);
    }
    if (app->stream_text_label) {
        markdown_view_set_markdown(app->stream_text_label, text,
                                   markdown_link_activate, app);
        gtk_widget_set_visible(app->stream_text_label, has_text);
    }
    chat_commit_stream(app);
}

static gboolean history_top_ready_cb(gpointer data)
{
    App *app = data;
    app->history_ready_timeout = 0;
    app->history_suppress_top_load = FALSE;
    return G_SOURCE_REMOVE;
}

static gboolean history_prepend_done_cb(gpointer data)
{
    App *app = data;
    app->prepend_timeout = 0;
    app->prepend_pending = FALSE;
    return G_SOURCE_REMOVE;
}

static void history_cancel_timers(App *app)
{
    if (app->history_ready_timeout) {
        g_source_remove(app->history_ready_timeout);
        app->history_ready_timeout = 0;
    }
    if (app->prepend_timeout) {
        g_source_remove(app->prepend_timeout);
        app->prepend_timeout = 0;
    }
    app->prepend_pending = FALSE;
    app->history_suppress_top_load = FALSE;
}

static void history_reset(App *app)
{
    if (!app)
        return;
    history_cancel_timers(app);
    if (app->history_cursor) {
        ada_history_cursor_free(app->history_cursor);
        app->history_cursor = NULL;
    }
}

static void chat_clear(App *app)
{
    if (!app)
        return;
    history_reset(app);
    app->history_limit_reached = FALSE;
    if (app->chat_box) {
        GtkWidget *child;
        while ((child = gtk_widget_get_first_child(app->chat_box)) != NULL)
            gtk_box_remove(GTK_BOX(app->chat_box), child);
    }
    chat_commit_stream(app);
    app->stick_bottom = TRUE;
    if (app->sys_line)
        g_string_truncate(app->sys_line, 0);
    if (app->transcript)
        g_string_truncate(app->transcript, 0);
}

#define HISTORY_INITIAL_ITEMS 30
#define HISTORY_OLDER_BATCH 30

static GtkWidget *history_item_widget(App *app, const HistoryItem *item)
{
    if (!item)
        return NULL;
    if (item->kind == HISTORY_USER)
        return build_simple_bubble(app, CHAT_ROLE_USER, item->text);
    if (item->kind == HISTORY_TOOL)
        return build_tool_bubble(item->tool_phase, item->text);
    return build_assistant_bubble(app, item->text, item->thinking,
                                  NULL, NULL, NULL);
}

/* Show the newest messages of a session file immediately. Older entries are
 * loaded lazily by ada_history_cursor_load() when scrolling near the top. */
static void history_show_tail(App *app, const char *path, guint generation)
{
    if (!app || app->sh->exiting || app->session_generation != generation)
        return;
    gint64 perf_t0 = ada_perf_now_ms();
    chat_clear(app);
    ada_perf_log("history.chat_clear", perf_t0);
    if (!path || !*path)
        return;
    app->history_limit_reached = FALSE;
    app->history_cursor = ada_history_cursor_new(path);
    if (!app->history_cursor)
        return;
    GPtrArray *items = ada_history_cursor_load(app->history_cursor,
                                               HISTORY_INITIAL_ITEMS);
    ada_perf_log("history.load_tail", perf_t0);
    if (items) {
        for (guint i = 0; i < items->len; i++) {
            HistoryItem *item = g_ptr_array_index(items, i);
            GtkWidget *widget = history_item_widget(app, item);
            if (widget && app->chat_box)
                gtk_box_append(GTK_BOX(app->chat_box), widget);
        }
        g_ptr_array_unref(items);
    }
    ada_perf_log("history.build_widgets", perf_t0);
    app->stick_bottom = TRUE;
    app->history_suppress_top_load = TRUE;
    if (app->history_ready_timeout)
        g_source_remove(app->history_ready_timeout);
    app->history_ready_timeout = g_timeout_add(350, history_top_ready_cb, app);
    chat_scroll_to_bottom_later(app);
}

static void history_load_older(App *app)
{
    if (!app || app->sh->exiting || !app->history_cursor || !app->chat_box)
        return;
    gint64 perf_t0 = ada_perf_now_ms();
    if (app->prepend_pending || app->history_limit_reached ||
        ada_history_cursor_eof(app->history_cursor))
        return;
    guint current = chat_child_count(app);
    if (current >= HISTORY_MAX_LOADED) {
        app->history_limit_reached = TRUE;
        return;
    }
    guint take = HISTORY_OLDER_BATCH;
    if (take > HISTORY_MAX_LOADED - current)
        take = HISTORY_MAX_LOADED - current;
    GPtrArray *items = ada_history_cursor_load(app->history_cursor, take);
    if (!items)
        return;
    if (items->len == 0) {
        g_ptr_array_unref(items);
        return;
    }
    GtkAdjustment *adj = app->chat_scroll
        ? gtk_scrolled_window_get_vadjustment(app->chat_scroll) : NULL;
    if (adj) {
        app->prepend_pending = TRUE;
        app->prepend_last_upper = gtk_adjustment_get_upper(adj);
        if (app->prepend_timeout)
            g_source_remove(app->prepend_timeout);
        app->prepend_timeout = g_timeout_add(250, history_prepend_done_cb, app);
    }
    for (guint i = items->len; i > 0; i--) {
        HistoryItem *item = g_ptr_array_index(items, i - 1);
        GtkWidget *widget = history_item_widget(app, item);
        if (widget)
            gtk_box_prepend(GTK_BOX(app->chat_box), widget);
    }
    g_ptr_array_unref(items);
    if (chat_child_count(app) >= HISTORY_MAX_LOADED) {
        app->history_limit_reached = TRUE;
        GtkWidget *notice = gtk_label_new(HISTORY_NOTICE_TEXT);
        gtk_widget_add_css_class(notice, "dim-label");
        gtk_widget_set_margin_top(notice, 6);
        gtk_widget_set_margin_bottom(notice, 6);
        gtk_box_prepend(GTK_BOX(app->chat_box), notice);
    }
    ada_perf_log("history.load_older", perf_t0);
}

static void append_transcript(App *app, const char *text)
{
    if (!text || !*text)
        return;
    transcript_log(app, text);
    if (!app->sys_line)
        app->sys_line = g_string_new(NULL);
    g_string_append(app->sys_line, text);
    for (;;) {
        char *nl = strchr(app->sys_line->str, '\n');
        if (!nl)
            break;
        gsize len = (gsize)(nl - app->sys_line->str);
        char *line = g_strndup(app->sys_line->str, len);
        g_string_erase(app->sys_line, 0, (gssize)len + 1);
        if (len > 0 && line[len - 1] == '\r')
            line[len - 1] = '\0';
        if (*line)
            show_notice(app, line, FALSE);
        g_free(line);
    }
    if (app->sys_line->len > 4096) {
        /* avoid unbounded partial line */
        chat_add_simple_bubble(app, CHAT_ROLE_SYSTEM, app->sys_line->str);
        g_string_truncate(app->sys_line, 0);
    }
}

static void append_truncated(App *app, const char *text, gsize max_bytes)
{
    if (!text || !*text)
        return;
    gsize len = strlen(text);
    if (len <= max_bytes) {
        append_transcript(app, text);
        return;
    }
    gsize cut = max_bytes;
    while (cut > 0 && (((unsigned char)text[cut]) & 0xC0) == 0x80)
        cut--;
    char *tmp = g_strdup_printf("%.*s…", (int)cut, text);
    append_transcript(app, tmp);
    g_free(tmp);
}

static AdaSessionInfo *find_session_by_path(App *app, const char *path)
{
    if (!app->sh->sessions || !path)
        return NULL;
    for (guint i = 0; i < app->sh->sessions->len; i++) {
        AdaSessionInfo *info = g_ptr_array_index(app->sh->sessions, i);
        if (g_strcmp0(info->path, path) == 0)
            return info;
    }
    return NULL;
}

static void update_session_meta(App *app)
{
    if (!app->sh->sessions || !app->state)
        return;
    const char *sf = pi_session_state_session_file(app->state);
    if (!sf || !*sf)
        return;
    AdaSessionInfo *info = find_session_by_path(app, sf);
    if (info && info->cwd && *info->cwd) {
        if (g_strcmp0(app->current_cwd, info->cwd) != 0) {
            g_free(app->current_cwd);
            app->current_cwd = g_strdup(info->cwd);
        }
    }
}

static gboolean row_is_current(App *app, const AdaSessionInfo *info)
{
    if (!app || !info || !app->sh)
        return FALSE;
    App *active = app->sh->active_tab;
    if (!active)
        return FALSE;
    const char *cur = (active->view_session_path && *active->view_session_path)
        ? active->view_session_path
        : (active->state ? pi_session_state_session_file(active->state) : NULL);
    return cur && g_strcmp0(cur, info->path) == 0;
}

static gboolean session_cwd_is_missing(const AdaSessionInfo *info)
{
    return info && info->cwd && *info->cwd &&
           !g_file_test(info->cwd, G_FILE_TEST_IS_DIR);
}

static void on_session_row_activated(GtkListBox *box, GtkListBoxRow *row,
                                     gpointer user_data)
{
    (void)box;
    App *app = user_data;
    AdaSessionInfo *info = g_object_get_data(G_OBJECT(row), "ada-session");
    if (!info)
        return;
    switch_to_session(app, info);
}

static GtkWidget *build_session_row(App *app, AdaSessionInfo *info,
                                    gboolean is_current)
{
    GtkWidget *row = gtk_list_box_row_new();
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
    g_object_set_data(G_OBJECT(row), "ada-session", info);

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_margin_top(outer, 6);
    gtk_widget_set_margin_bottom(outer, 6);
    gtk_widget_set_margin_start(outer, 8);
    gtk_widget_set_margin_end(outer, 6);
    gtk_widget_add_css_class(outer, "ada-session-row");

    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    char *title = ada_session_display_name(info);
    GtkWidget *title_lbl = gtk_label_new(title);
    g_free(title);
    gtk_label_set_xalign(GTK_LABEL(title_lbl), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(title_lbl), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(title_lbl, TRUE);
    gtk_widget_add_css_class(title_lbl, "ada-session-title");
    gtk_box_append(GTK_BOX(top), title_lbl);

    gboolean cwd_missing = session_cwd_is_missing(info);
    if (cwd_missing) {
        GtkWidget *warn = gtk_label_new(tr("目录缺失"));
        gtk_widget_add_css_class(warn, "error");
        gtk_widget_add_css_class(warn, "ada-session-meta");
        gtk_box_append(GTK_BOX(top), warn);
    }

    gtk_box_append(GTK_BOX(outer), top);

    GtkGesture *right_click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(right_click),
                                  GDK_BUTTON_SECONDARY);
    gtk_event_controller_set_propagation_phase(
        GTK_EVENT_CONTROLLER(right_click), GTK_PHASE_CAPTURE);
    g_signal_connect(right_click, "pressed",
                     G_CALLBACK(on_session_row_right_pressed), app);
    gtk_widget_add_controller(row, GTK_EVENT_CONTROLLER(right_click));

    if (info->cwd && *info->cwd) {
        GtkWidget *cwd_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
        gtk_box_append(GTK_BOX(cwd_row), ada_icon_new("folder", 12));
        GtkWidget *cwd_lbl = gtk_label_new(info->cwd);
        gtk_label_set_xalign(GTK_LABEL(cwd_lbl), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(cwd_lbl), PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_set_hexpand(cwd_lbl, TRUE);
        if (cwd_missing)
            gtk_widget_add_css_class(cwd_lbl, "error");
        else
            gtk_widget_add_css_class(cwd_lbl, "dim-label");
        gtk_widget_add_css_class(cwd_lbl, "ada-session-meta");
        gtk_box_append(GTK_BOX(cwd_row), cwd_lbl);
        gtk_box_append(GTK_BOX(outer), cwd_row);
    }

    if (info->preview && *info->preview &&
        g_strcmp0(info->preview, info->name) != 0) {
        GtkWidget *prev = gtk_label_new(info->preview);
        gtk_label_set_xalign(GTK_LABEL(prev), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(prev), PANGO_ELLIPSIZE_END);
        gtk_widget_add_css_class(prev, "dim-label");
        gtk_widget_add_css_class(prev, "ada-session-meta");
        gtk_box_append(GTK_BOX(outer), prev);
    }

    GDateTime *dt = g_date_time_new_from_unix_local(info->mtime / 1000000);
    char *time_str = dt ? g_date_time_format(dt, "%m-%d %H:%M") : g_strdup("");
    if (dt)
        g_date_time_unref(dt);
    char *meta = g_strdup_printf("%s%s%s", time_str,
                                 (info->model && *info->model) ? " · " : "",
                                 (info->model && *info->model) ? info->model : "");
    g_free(time_str);
    GtkWidget *meta_lbl = gtk_label_new(meta);
    g_free(meta);
    gtk_label_set_xalign(GTK_LABEL(meta_lbl), 0.0f);
    gtk_widget_add_css_class(meta_lbl, "dim-label");
    gtk_widget_add_css_class(meta_lbl, "ada-session-meta");
    gtk_box_append(GTK_BOX(outer), meta_lbl);

    if (is_current)
        gtk_widget_add_css_class(outer, "current-session");
    if (cwd_missing) {
        char *tip = g_strdup_printf(tr("%s\n原工作目录不存在：%s"),
                                    info->path ? info->path : "", info->cwd);
        gtk_widget_set_tooltip_text(row, tip);
        g_free(tip);
    } else {
        gtk_widget_set_tooltip_text(row, info->path ? info->path : "");
    }
    g_object_set_data(G_OBJECT(row), "ada-row-outer", outer);
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), outer);
    return row;
}

static void update_session_list_filter(App *app)
{
    if (!app || !app->sh->session_list)
        return;
    const char *needle = app->sh->session_search
        ? gtk_editable_get_text(app->sh->session_search) : NULL;
    for (GtkWidget *row = gtk_widget_get_first_child(
             GTK_WIDGET(app->sh->session_list));
         row; row = gtk_widget_get_next_sibling(row)) {
        AdaSessionInfo *info = g_object_get_data(G_OBJECT(row), "ada-session");
        gtk_widget_set_visible(row, ada_session_matches(info, needle));
    }
}

static void update_session_current_row(App *app)
{
    if (!app || !app->sh->session_list)
        return;
    for (GtkWidget *row = gtk_widget_get_first_child(
             GTK_WIDGET(app->sh->session_list));
         row; row = gtk_widget_get_next_sibling(row)) {
        AdaSessionInfo *info = g_object_get_data(G_OBJECT(row), "ada-session");
        GtkWidget *outer = g_object_get_data(G_OBJECT(row), "ada-row-outer");
        if (!outer)
            continue;
        if (row_is_current(app, info))
            gtk_widget_add_css_class(outer, "current-session");
        else
            gtk_widget_remove_css_class(outer, "current-session");
    }
}

static void rebuild_session_list(App *app)
{
    if (!app->sh->session_list)
        return;
    gtk_list_box_remove_all(app->sh->session_list);
    if (!app->sh->sessions)
        return;
    for (guint i = 0; i < app->sh->sessions->len; i++) {
        AdaSessionInfo *info = g_ptr_array_index(app->sh->sessions, i);
        GtkWidget *row = build_session_row(app, info, row_is_current(app, info));
        gtk_list_box_append(app->sh->session_list, row);
    }
    update_session_list_filter(app);
}

static void session_scan_thread(GTask *task, gpointer source,
                                gpointer task_data, GCancellable *cancellable)
{
    (void)source;
    (void)cancellable;
    SessionScanJob *job = task_data;
    GPtrArray *arr = ada_sessions_scan(job->root);
    g_task_return_pointer(task, arr, (GDestroyNotify)g_ptr_array_unref);
}

static void session_scan_done(GObject *source, GAsyncResult *res,
                              gpointer user_data)
{
    (void)source;
    SessionScanJob *job = user_data;
    App *app = job->app;
    GError *err = NULL;
    GPtrArray *arr = g_task_propagate_pointer(G_TASK(res), &err);
    if (err) {
        if (g_getenv("ADA_DEBUG"))
            g_printerr("ADA_DEBUG: session scan failed: %s\n", err->message);
        g_clear_error(&err);
    }
    if (app) {
        app->sh->scan_jobs = g_slist_remove(app->sh->scan_jobs, job);
        app->sh->sessions_scan_running = FALSE;
        if (!app->sh->exiting && job->seq == app->sh->sessions_scan_seq && arr) {
            if (app->sh->sessions)
                g_ptr_array_free(app->sh->sessions, TRUE);
            app->sh->sessions = arr;
            arr = NULL;
            update_session_meta(app);
            rebuild_session_list(app);
        }
        if (!app->sh->exiting && app->sh->sessions_scan_pending) {
            app->sh->sessions_scan_pending = FALSE;
            sessions_reload(app);
        }
    }
    if (arr)
        g_ptr_array_unref(arr);
    g_free(job->root);
    g_free(job);
}

static void sessions_reload(App *app)
{
    if (!app || app->sh->exiting)
        return;
    app->sh->sessions_scan_seq++;
    if (app->sh->sessions_scan_running) {
        app->sh->sessions_scan_pending = TRUE;
        return;
    }
    app->sh->sessions_scan_running = TRUE;
    app->sh->sessions_scan_pending = FALSE;
    const char *root = (app->sh->config.session_dir && *app->sh->config.session_dir)
        ? app->sh->config.session_dir : NULL;
    SessionScanJob *job = g_new0(SessionScanJob, 1);
    job->root = root ? g_strdup(root) : NULL;
    job->seq = app->sh->sessions_scan_seq;
    job->app = app->sh->shell ? app->sh->shell : app;
    app->sh->scan_jobs = g_slist_prepend(app->sh->scan_jobs, job);
    GTask *task = g_task_new(NULL, NULL, session_scan_done, job);
    g_task_set_task_data(task, job, NULL);
    g_task_run_in_thread(task, session_scan_thread);
    g_object_unref(task);
}

static gboolean session_search_timeout_cb(gpointer user_data)
{
    App *app = user_data;
    app->sh->session_search_timeout = 0;
    update_session_list_filter(app);
    return G_SOURCE_REMOVE;
}

static void on_session_search_changed(GtkSearchEntry *entry, gpointer user_data)
{
    (void)entry;
    App *app = user_data;
    if (app->sh->session_search_timeout) {
        g_source_remove(app->sh->session_search_timeout);
        app->sh->session_search_timeout = 0;
    }
    app->sh->session_search_timeout = g_timeout_add(120,
                                                session_search_timeout_cb, app);
}

static void on_sessions_refresh_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    sessions_reload(user_data);
}

typedef struct {
    App *app;
    char *path;
    GtkWindow *window;
    GtkEntry *entry;
} RenameDialogCtx;

static void rename_ctx_free(gpointer data)
{
    RenameDialogCtx *ctx = data;
    g_free(ctx->path);
    g_free(ctx);
}

static void request_rename_session(App *app, const char *path,
                                   const char *new_name)
{
    if (!app || !path || !*path)
        return;
    g_free(app->sh->pending_rename_path);
    g_free(app->sh->pending_rename_name);
    app->sh->pending_rename_path = g_strdup(path);
    app->sh->pending_rename_name = g_strdup(new_name ? new_name : "");
    app->sh->pending_rename_sent = FALSE;
    if (app->sh->tabs) {
        for (guint i = 0; i < app->sh->tabs->len; i++) {
            App *tab = g_ptr_array_index(app->sh->tabs, i);
            const char *cur = tab->state
                ? pi_session_state_session_file(tab->state) : NULL;
            if (cur && g_strcmp0(cur, path) == 0) {
                apply_pending_rename(tab);
                return;
            }
            if (tab->view_session_path &&
                g_strcmp0(tab->view_session_path, path) == 0) {
                apply_pending_rename(tab);
                return;
            }
        }
    }
    AdaSessionInfo *info = find_session_by_path(app, path);
    if (info)
        switch_to_session(app, info);
}

static void on_rename_dialog_ok(GtkButton *button, gpointer user_data)
{
    (void)button;
    RenameDialogCtx *ctx = user_data;
    char *name = g_strdup(gtk_editable_get_text(GTK_EDITABLE(ctx->entry)));
    g_strstrip(name);
    App *app = ctx->app;
    char *path = g_strdup(ctx->path);
    gtk_window_destroy(ctx->window);
    if (*name)
        request_rename_session(app, path, name);
    else
        request_rename_session(app, path, "");
    g_free(path);
    g_free(name);
}

static void on_rename_dialog_cancel(GtkButton *button, gpointer user_data)
{
    (void)button;
    RenameDialogCtx *ctx = user_data;
    gtk_window_destroy(ctx->window);
}

static void present_rename_session_dialog(App *app, const AdaSessionInfo *info)
{
    if (!app || !info)
        return;
    if (app->state && pi_session_state_status(app->state) == PI_AGENT_RUNNING) {
        show_error_line(app, tr("重命名"), tr("当前正在运行，请先停止"));
        return;
    }
    GtkWidget *win = gtk_window_new();
    gtk_window_set_transient_for(GTK_WINDOW(win), app->sh->window);
    gtk_window_set_modal(GTK_WINDOW(win), TRUE);
    gtk_window_set_title(GTK_WINDOW(win), tr("重命名会话"));
    gtk_window_set_default_size(GTK_WINDOW(win), 420, -1);
    track_child_window(app, GTK_WINDOW(win));
    RenameDialogCtx *ctx = g_new0(RenameDialogCtx, 1);
    ctx->app = app;
    ctx->path = g_strdup(info->path);
    ctx->window = GTK_WINDOW(win);
    g_object_set_data_full(G_OBJECT(win), "ada-rename-ctx", ctx, rename_ctx_free);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(box, 12);
    gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    gtk_box_append(GTK_BOX(box), gtk_label_new(tr("会话名称：")));
    GtkWidget *entry = gtk_entry_new();
    ctx->entry = GTK_ENTRY(entry);
    gtk_editable_set_text(GTK_EDITABLE(entry), info->name ? info->name : "");
    gtk_box_append(GTK_BOX(box), entry);
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label(tr("取消"));
    GtkWidget *ok = gtk_button_new_with_label(tr("保存"));
    gtk_widget_add_css_class(ok, "suggested-action");
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_rename_dialog_cancel), ctx);
    g_signal_connect(ok, "clicked", G_CALLBACK(on_rename_dialog_ok), ctx);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), ok);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(GTK_WINDOW(win), box);
    gtk_window_present(GTK_WINDOW(win));
}

typedef struct {
    App *app;
    char *path;
    GtkWindow *window;
} DeleteDialogCtx;

static void delete_ctx_free(gpointer data)
{
    DeleteDialogCtx *ctx = data;
    g_free(ctx->path);
    g_free(ctx);
}

static void on_delete_dialog_ok(GtkButton *button, gpointer user_data)
{
    (void)button;
    DeleteDialogCtx *ctx = user_data;
    App *app = ctx->app;
    char *path = g_strdup(ctx->path);
    gtk_window_destroy(ctx->window);
    AdaSessionInfo *info = find_session_by_path(app, path);
    if (!info) {
        show_error_line(app, tr("删除会话"), tr("未找到会话文件"));
        g_free(path);
        return;
    }
    Shared *sh = app->sh;
    GPtrArray *matches = g_ptr_array_new();
    if (sh->tabs) {
        for (guint i = 0; i < sh->tabs->len; i++) {
            App *tab = g_ptr_array_index(sh->tabs, i);
            const char *sf = tab->state
                ? pi_session_state_session_file(tab->state) : NULL;
            if (!sf || !*sf)
                sf = tab->view_session_path;
            if (sf && g_strcmp0(sf, path) == 0) {
                if (tab->state &&
                    pi_session_state_status(tab->state) == PI_AGENT_RUNNING) {
                    show_error_line(tab, tr("删除会话"),
                                    tr("当前会话正在运行，请先停止"));
                    g_ptr_array_free(matches, TRUE);
                    g_free(path);
                    return;
                }
                g_ptr_array_add(matches, tab);
            }
        }
    }
    for (guint i = 0; i < matches->len; i++)
        tab_close(g_ptr_array_index(matches, i));
    g_ptr_array_free(matches, TRUE);
    if (!ada_session_delete(info)) {
        show_error_line(app, tr("删除会话"), tr("删除会话文件失败"));
        g_free(path);
        sessions_reload(app);
        return;
    }
    sessions_reload(app);
    schedule_refresh(app);
    g_free(path);
}

static void on_delete_dialog_cancel(GtkButton *button, gpointer user_data)
{
    (void)button;
    DeleteDialogCtx *ctx = user_data;
    gtk_window_destroy(ctx->window);
}

static void present_delete_session_dialog(App *app, const AdaSessionInfo *info)
{
    if (!app || !info || !app->sh)
        return;
    Shared *sh = app->sh;
    if (sh->tabs) {
        for (guint i = 0; i < sh->tabs->len; i++) {
            App *tab = g_ptr_array_index(sh->tabs, i);
            const char *sf = tab->state
                ? pi_session_state_session_file(tab->state) : NULL;
            if (!sf || !*sf)
                sf = tab->view_session_path;
            if (sf && g_strcmp0(sf, info->path) == 0 && tab->state &&
                pi_session_state_status(tab->state) == PI_AGENT_RUNNING) {
                show_error_line(tab, tr("删除会话"),
                                tr("当前会话正在运行，请先停止"));
                return;
            }
        }
    }
    GtkWidget *win = gtk_window_new();
    gtk_window_set_transient_for(GTK_WINDOW(win), sh->window);
    gtk_window_set_modal(GTK_WINDOW(win), TRUE);
    gtk_window_set_title(GTK_WINDOW(win), tr("删除会话"));
    gtk_window_set_default_size(GTK_WINDOW(win), 420, -1);
    track_child_window(app, GTK_WINDOW(win));
    DeleteDialogCtx *ctx = g_new0(DeleteDialogCtx, 1);
    ctx->app = app;
    ctx->path = g_strdup(info->path);
    ctx->window = GTK_WINDOW(win);
    g_object_set_data_full(G_OBJECT(win), "ada-delete-ctx", ctx, delete_ctx_free);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 12);
    gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    char *msg = g_strdup_printf(tr("确定删除会话文件？\n%s"), info->path);
    GtkWidget *lbl = gtk_label_new(msg);
    g_free(msg);
    gtk_label_set_wrap(GTK_LABEL(lbl), TRUE);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_box_append(GTK_BOX(box), lbl);
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label(tr("取消"));
    GtkWidget *del = gtk_button_new_with_label(tr("删除"));
    gtk_widget_add_css_class(del, "destructive-action");
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_delete_dialog_cancel), ctx);
    g_signal_connect(del, "clicked", G_CALLBACK(on_delete_dialog_ok), ctx);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), del);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(GTK_WINDOW(win), box);
    gtk_window_present(GTK_WINDOW(win));
}

static void launch_directory_in_file_manager(App *app, const char *dir,
                                            const char *error_prefix)
{
    if (!dir || !*dir || !g_file_test(dir, G_FILE_TEST_IS_DIR)) {
        show_error_line(app, error_prefix, tr("目录不存在"));
        return;
    }
    char *uri = g_filename_to_uri(dir, NULL, NULL);
    GError *err = NULL;
    if (!uri || !g_app_info_launch_default_for_uri(uri, NULL, &err)) {
        show_error_line(app, error_prefix,
                        err ? err->message : tr("无法打开目录"));
    }
    g_clear_error(&err);
    g_free(uri);
}

static void session_context_popover_closed(GtkPopover *popover, gpointer user_data)
{
    (void)user_data;
    GtkWidget *w = GTK_WIDGET(popover);
    if (gtk_widget_get_parent(w))
        gtk_widget_unparent(w);
}

static void on_session_context_open_dir(GtkButton *button, gpointer user_data)
{
    (void)button;
    GtkWidget *pop = GTK_WIDGET(user_data);
    App *app = g_object_get_data(G_OBJECT(pop), "ada-app");
    const char *path = g_object_get_data(G_OBJECT(pop), "ada-path");
    char *copy = g_strdup(path);
    char *cwd = NULL;
    if (app && copy) {
        AdaSessionInfo *info = find_session_by_path(app, copy);
        if (info && info->cwd)
            cwd = g_strdup(info->cwd);
    }
    gtk_popover_popdown(GTK_POPOVER(pop));
    if (app && cwd)
        launch_directory_in_file_manager(app, cwd, tr("打开所在目录"));
    g_free(cwd);
    g_free(copy);
}

static void on_session_context_rename(GtkButton *button, gpointer user_data)
{
    (void)button;
    GtkWidget *pop = GTK_WIDGET(user_data);
    App *app = g_object_get_data(G_OBJECT(pop), "ada-app");
    const char *path = g_object_get_data(G_OBJECT(pop), "ada-path");
    char *copy = g_strdup(path);
    gtk_popover_popdown(GTK_POPOVER(pop));
    if (app && copy) {
        AdaSessionInfo *info = find_session_by_path(app, copy);
        if (info)
            present_rename_session_dialog(app, info);
    }
    g_free(copy);
}

static void on_session_context_delete(GtkButton *button, gpointer user_data)
{
    (void)button;
    GtkWidget *pop = GTK_WIDGET(user_data);
    App *app = g_object_get_data(G_OBJECT(pop), "ada-app");
    const char *path = g_object_get_data(G_OBJECT(pop), "ada-path");
    char *copy = g_strdup(path);
    gtk_popover_popdown(GTK_POPOVER(pop));
    if (app && copy) {
        AdaSessionInfo *info = find_session_by_path(app, copy);
        if (info)
            present_delete_session_dialog(app, info);
    }
    g_free(copy);
}

static void on_session_row_right_pressed(GtkGestureClick *gesture, int n_press,
                                         double x, double y, gpointer user_data)
{
    (void)n_press;
    App *app = user_data;
    GtkWidget *row = gtk_event_controller_get_widget(
        GTK_EVENT_CONTROLLER(gesture));
    if (!row)
        return;
    gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
    AdaSessionInfo *info = g_object_get_data(G_OBJECT(row), "ada-session");
    if (!info)
        return;

    GtkWidget *pop = gtk_popover_new();
    gtk_popover_set_has_arrow(GTK_POPOVER(pop), TRUE);
    g_object_set_data(G_OBJECT(pop), "ada-app", app);
    g_object_set_data_full(G_OBJECT(pop), "ada-path",
                           g_strdup(info->path), g_free);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_margin_top(box, 6);
    gtk_widget_set_margin_bottom(box, 6);
    gtk_widget_set_margin_start(box, 6);
    gtk_widget_set_margin_end(box, 6);
    GtkWidget *open_btn = gtk_button_new_with_label(tr("打开所在目录"));
    gtk_button_set_has_frame(GTK_BUTTON(open_btn), FALSE);
    gboolean cwd_ok = info->cwd && *info->cwd &&
                      g_file_test(info->cwd, G_FILE_TEST_IS_DIR);
    gtk_widget_set_sensitive(open_btn, cwd_ok);
    if (!cwd_ok)
        gtk_widget_set_tooltip_text(open_btn, tr("工作目录不存在"));
    GtkWidget *rename_btn = gtk_button_new_with_label(tr("重命名会话"));
    gtk_button_set_has_frame(GTK_BUTTON(rename_btn), FALSE);
    GtkWidget *delete_btn = gtk_button_new_with_label(tr("删除会话"));
    gtk_button_set_has_frame(GTK_BUTTON(delete_btn), FALSE);
    gtk_widget_add_css_class(delete_btn, "error");
    g_signal_connect(open_btn, "clicked",
                     G_CALLBACK(on_session_context_open_dir), pop);
    g_signal_connect(rename_btn, "clicked",
                     G_CALLBACK(on_session_context_rename), pop);
    g_signal_connect(delete_btn, "clicked",
                     G_CALLBACK(on_session_context_delete), pop);
    GtkWidget *sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_box_append(GTK_BOX(box), open_btn);
    gtk_box_append(GTK_BOX(box), sep);
    gtk_box_append(GTK_BOX(box), rename_btn);
    gtk_box_append(GTK_BOX(box), delete_btn);
    gtk_popover_set_child(GTK_POPOVER(pop), box);
    g_signal_connect(pop, "closed",
                     G_CALLBACK(session_context_popover_closed), NULL);

    gtk_widget_set_parent(pop, row);
    GdkRectangle rect = { (int)x, (int)y, 1, 1 };
    gtk_popover_set_pointing_to(GTK_POPOVER(pop), &rect);
    gtk_popover_popup(GTK_POPOVER(pop));
}

/* ---- Missing cwd handling ---- */

typedef struct {
    App *app;
    char *path;
    GtkWindow *window;
    GtkWidget *delete_check;
} MissingCwdCtx;

static void missing_cwd_ctx_free(gpointer data)
{
    MissingCwdCtx *ctx = data;
    g_free(ctx->path);
    g_free(ctx);
}

static void on_missing_cwd_cancel(GtkButton *button, gpointer user_data)
{
    (void)button;
    MissingCwdCtx *ctx = user_data;
    gtk_window_destroy(ctx->window);
}

static void on_missing_cwd_open_dir(GtkButton *button, gpointer user_data)
{
    (void)button;
    MissingCwdCtx *ctx = user_data;
    if (!ctx->app || !ctx->path)
        return;
    char *dir = g_path_get_dirname(ctx->path);
    launch_directory_in_file_manager(ctx->app, dir,
                                     tr("打开会话文件所在目录"));
    g_free(dir);
}

static void on_missing_cwd_delete(GtkButton *button, gpointer user_data)
{
    (void)button;
    MissingCwdCtx *ctx = user_data;
    App *app = ctx->app;
    char *path = g_strdup(ctx->path);
    gtk_window_destroy(ctx->window);
    AdaSessionInfo *info = find_session_by_path(app, path);
    if (info)
        present_delete_session_dialog(app, info);
    else
        show_error_line(app, tr("删除会话"), tr("未找到会话文件"));
    g_free(path);
}

static void on_missing_cwd_continue(GtkButton *button, gpointer user_data)
{
    (void)button;
    MissingCwdCtx *ctx = user_data;
    App *app = ctx->app;
    char *path = g_strdup(ctx->path);
    gboolean delete_old = ctx->delete_check &&
        gtk_check_button_get_active(GTK_CHECK_BUTTON(ctx->delete_check));
    gtk_window_destroy(ctx->window);
    fork_choose_dir(app, path, delete_old);
    g_free(path);
}

static void show_missing_cwd_dialog(App *app, const AdaSessionInfo *info)
{
    if (!app || !info || !info->path)
        return;
    GtkWidget *win = gtk_window_new();
    gtk_window_set_transient_for(GTK_WINDOW(win), app->sh->window);
    gtk_window_set_modal(GTK_WINDOW(win), TRUE);
    gtk_window_set_title(GTK_WINDOW(win), tr("原本工作目录缺失"));
    gtk_window_set_default_size(GTK_WINDOW(win), 560, -1);
    track_child_window(app, GTK_WINDOW(win));

    MissingCwdCtx *ctx = g_new0(MissingCwdCtx, 1);
    ctx->app = app;
    ctx->path = g_strdup(info->path);
    ctx->window = GTK_WINDOW(win);
    g_object_set_data_full(G_OBJECT(win), "ada-missing-cwd-ctx", ctx,
                           missing_cwd_ctx_free);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 12);
    gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);

    char *msg = g_strdup_printf(
        tr("该会话保存的工作目录不存在，无法直接打开。\n\n工作目录：%s\n会话文件：%s"),
        (info->cwd && *info->cwd) ? info->cwd : tr("（未知）"),
        info->path);
    GtkWidget *lbl = gtk_label_new(msg);
    g_free(msg);
    gtk_label_set_wrap(GTK_LABEL(lbl), TRUE);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(lbl), TRUE);
    gtk_box_append(GTK_BOX(box), lbl);

    GtkWidget *continue_section = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *continue_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *check = gtk_check_button_new_with_label(tr("是否删除旧的会话？"));
    gtk_check_button_set_active(GTK_CHECK_BUTTON(check), TRUE);
    gtk_widget_set_hexpand(check, TRUE);
    ctx->delete_check = check;
    GtkWidget *cont = gtk_button_new_with_label(tr("在其它目录继续…"));
    gtk_widget_add_css_class(cont, "suggested-action");
    g_signal_connect(cont, "clicked", G_CALLBACK(on_missing_cwd_continue), ctx);
    gtk_box_append(GTK_BOX(continue_row), check);
    gtk_box_append(GTK_BOX(continue_row), cont);
    gtk_box_append(GTK_BOX(continue_section), continue_row);

    GtkWidget *hint = gtk_label_new(
        tr("选择“在其它目录继续”后，将在所选目录创建派生会话；勾选删除时，仅在派生成功后删除原会话。"));
    gtk_label_set_wrap(GTK_LABEL(hint), TRUE);
    gtk_label_set_xalign(GTK_LABEL(hint), 0.0f);
    gtk_widget_add_css_class(hint, "dim-label");
    gtk_box_append(GTK_BOX(continue_section), hint);
    gtk_box_append(GTK_BOX(box), continue_section);
    gtk_box_append(GTK_BOX(box),
                   gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));

    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *open_dir = gtk_button_new_with_label(tr("打开会话文件所在目录"));
    GtkWidget *del = gtk_button_new_with_label(tr("删除会话…"));
    GtkWidget *cancel = gtk_button_new_with_label(tr("取消"));
    gtk_widget_add_css_class(del, "destructive-action");
    g_signal_connect(open_dir, "clicked", G_CALLBACK(on_missing_cwd_open_dir), ctx);
    g_signal_connect(del, "clicked", G_CALLBACK(on_missing_cwd_delete), ctx);
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_missing_cwd_cancel), ctx);
    gtk_box_append(GTK_BOX(buttons), open_dir);
    gtk_box_append(GTK_BOX(buttons), del);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(box), buttons);

    gtk_window_set_child(GTK_WINDOW(win), box);
    gtk_window_present(GTK_WINDOW(win));
}

/* ---- Attachments ---- */
static void update_attach_box_visibility(App *app)
{
    if (!app->attach_box)
        return;
    gboolean any = app->attachments && app->attachments->len > 0;
    gtk_widget_set_visible(app->attach_box, any);
}

static void on_attachment_remove_clicked(GtkButton *button, gpointer user_data)
{
    App *app = user_data;
    AdaAttachment *att = g_object_get_data(G_OBJECT(button), "ada-att");
    if (!att || !app->attachments || !app->attach_chips)
        return;
    for (guint i = 0; i < app->attachments->len; i++) {
        if (g_ptr_array_index(app->attachments, i) == att) {
            GtkWidget *chip = g_ptr_array_index(app->attach_chips, i);
            if (chip && app->attach_box)
                gtk_box_remove(GTK_BOX(app->attach_box), chip);
            g_ptr_array_remove_index(app->attach_chips, i);
            g_ptr_array_remove_index(app->attachments, i);
            break;
        }
    }
    update_attach_box_visibility(app);
}

static void attachment_add_file(App *app, const char *path)
{
    if (!app->attachments)
        return;
    if (app->attachments->len >= 4) {
        show_error_line(app, tr("附件"), tr("最多一次添加 4 张图片"));
        return;
    }
    GError *err = NULL;
    AdaAttachment *att = ada_attachment_load(path, &err);
    if (!att) {
        show_error_line(app, tr("附件"), err ? err->message : tr("无法读取图片"));
        g_clear_error(&err);
        return;
    }
    GtkWidget *chip = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_add_css_class(chip, "ada-attachment-chip");
    GtkWidget *pic = gtk_picture_new_for_filename(att->path);
    gtk_picture_set_content_fit(GTK_PICTURE(pic), GTK_CONTENT_FIT_COVER);
    gtk_picture_set_can_shrink(GTK_PICTURE(pic), TRUE);
    gtk_widget_set_size_request(pic, 38, 38);
    gtk_box_append(GTK_BOX(chip), pic);
    char *name = g_strdup(att->name ? att->name : "image");
    if (g_utf8_strlen(name, -1) > 22) {
        const char *end = g_utf8_offset_to_pointer(name, 20);
        char *tmp = g_strdup_printf("%.*s…", (int)(end - name), name);
        g_free(name);
        name = tmp;
    }
    GtkWidget *lbl = gtk_label_new(name);
    g_free(name);
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    gtk_widget_set_tooltip_text(lbl, att->path);
    gtk_box_append(GTK_BOX(chip), lbl);
    GtkWidget *rm = ada_icon_button_new("close", tr("移除附件"));
    g_object_set_data(G_OBJECT(rm), "ada-att", att);
    g_signal_connect(rm, "clicked", G_CALLBACK(on_attachment_remove_clicked), app);
    gtk_box_append(GTK_BOX(chip), rm);
    g_ptr_array_add(app->attachments, att);
    g_ptr_array_add(app->attach_chips, chip);
    if (app->attach_box)
        gtk_box_append(GTK_BOX(app->attach_box), chip);
    update_attach_box_visibility(app);
}

static void on_attach_files_chosen(GObject *source, GAsyncResult *res,
                                   gpointer user_data)
{
    AsyncCtx *actx = user_data;
    App *app = async_ctx_detach(actx);
    g_free(actx);
    GError *err = NULL;
    GListModel *files = gtk_file_dialog_open_multiple_finish(
        GTK_FILE_DIALOG(source), res, &err);
    if (!files) {
        if (app && !dialog_was_cancelled(err))
            show_error_line(app, tr("附件"), err ? err->message : tr("无法打开文件选择器"));
        g_clear_error(&err);
        return;
    }
    if (app) {
        guint n = g_list_model_get_n_items(files);
        for (guint i = 0; i < n; i++) {
            GFile *f = g_list_model_get_item(files, i);
            if (!f)
                continue;
            char *path = g_file_get_path(f);
            if (path)
                attachment_add_file(app, path);
            g_free(path);
            g_object_unref(f);
        }
    }
    g_object_unref(files);
}

static void on_attach_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    GtkFileDialog *dlg = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dlg, tr("选择图片附件"));
    gtk_file_dialog_open_multiple(dlg, app->sh->window, NULL,
                                  on_attach_files_chosen,
                                  async_ctx_new(app));
    g_object_unref(dlg);
}

static void clear_attachments(App *app)
{
    if (!app || !app->attachments)
        return;
    if (app->attach_box && app->attach_chips) {
        for (guint i = 0; i < app->attach_chips->len; i++) {
            GtkWidget *chip = g_ptr_array_index(app->attach_chips, i);
            if (chip)
                gtk_box_remove(GTK_BOX(app->attach_box), chip);
        }
    }
    g_ptr_array_set_size(app->attach_chips, 0);
    g_ptr_array_set_size(app->attachments, 0);
    update_attach_box_visibility(app);
}

static void on_client_event(JsonObject *record, gpointer user_data)
{
    App *app = user_data;
    const char *type = pi_json_obj_get_string(record, "type");
    if (!type)
        return;

    if (g_strcmp0(type, "agent_settled") == 0) {
        request_session_stats(app);
    } else if (g_strcmp0(type, "thinking_level_changed") == 0) {
        sync_thinking_dropdown(app);
        if (app->state)
            set_config_string(&app->sh->config.thinking_level,
                              pi_session_state_thinking_level(app->state));
    } else if (g_strcmp0(type, "model_change") == 0 ||
               g_strcmp0(type, "model_changed") == 0) {
        if (app->client && pi_client_is_running(app->client)) {
            pi_client_request(app->client, "get_state", NULL, 10000,
                              on_state_resp, app, NULL);
            request_thinking_levels(app);
        }
    }

    if (g_strcmp0(type, "message_start") == 0) {
        JsonNode *mn = json_object_has_member(record, "message")
            ? json_object_get_member(record, "message") : NULL;
        if (mn && JSON_NODE_TYPE(mn) == JSON_NODE_OBJECT) {
            JsonObject *mo = json_node_get_object(mn);
            if (g_strcmp0(pi_json_obj_get_string(mo, "role"), "assistant") == 0)
                app->assistant_live = TRUE;
        }
    } else if (g_strcmp0(type, "message_end") == 0) {
        JsonNode *mn = json_object_has_member(record, "message")
            ? json_object_get_member(record, "message") : NULL;
        if (mn && JSON_NODE_TYPE(mn) == JSON_NODE_OBJECT) {
            JsonObject *mo = json_node_get_object(mn);
            const char *role = pi_json_obj_get_string(mo, "role");
            if (g_strcmp0(role, "assistant") == 0) {
                app->assistant_live = FALSE;
                char *thinking = extract_thinking_content(mo);
                char *text = extract_text_content(mo);
                chat_finish_assistant(app, text, thinking);
                if (thinking && *thinking) {
                    transcript_log(app, tr("[思考] "));
                    transcript_log(app, thinking);
                    transcript_log(app, "\n\n");
                }
                if (text && *text) {
                    transcript_log(app, "AI: ");
                    transcript_log(app, text);
                    transcript_log(app, "\n\n");
                }
                g_free(thinking);
                g_free(text);
                chat_scroll_to_bottom_later(app);
            }
        }
    } else if (g_strcmp0(type, "tool_execution_start") == 0) {
        const char *name = pi_json_obj_get_string(record, "toolName");
        GString *line = g_string_new(name ? name : "?");
        JsonNode *args = json_object_has_member(record, "args")
            ? json_object_get_member(record, "args") : NULL;
        if (args) {
            char *args_text = json_to_string(args, FALSE);
            g_string_append_c(line, ' ');
            g_string_append(line, args_text);
            g_free(args_text);
        }
        transcript_log(app, tr("[工具] "));
        transcript_log(app, line->str);
        transcript_log(app, "\n");
        chat_add_tool_bubble(app, TOOL_PHASE_RUN, line->str);
        g_string_free(line, TRUE);
        app->assistant_live = FALSE;
    } else if (g_strcmp0(type, "tool_execution_end") == 0) {
        const char *name = pi_json_obj_get_string(record, "toolName");
        gboolean is_error = pi_json_obj_get_bool(record, "isError", FALSE);
        gint64 duration = pi_json_obj_get_int(record, "durationMs", -1);
        ToolPhase phase = is_error ? TOOL_PHASE_RESULT_ERROR : TOOL_PHASE_RESULT;
        GString *status = g_string_new(name ? name : "?");
        g_string_append(status, is_error ? tr(" 失败") : tr(" 完成"));
        if (duration >= 0) {
            char *dur = g_strdup_printf(" (%" G_GINT64_FORMAT "ms)", duration);
            g_string_append(status, dur);
            g_free(dur);
        }

        GString *body = NULL;
        JsonNode *result = json_object_has_member(record, "result")
            ? json_object_get_member(record, "result") : NULL;
        if (result && JSON_NODE_TYPE(result) == JSON_NODE_OBJECT) {
            char *rtext = extract_text_content(json_node_get_object(result));
            if (rtext && *rtext) {
                body = g_string_new(NULL);
                g_string_append(body, rtext);
            }
            g_free(rtext);
        }

        /* Transcript keeps the classic "[工具] ...\n  result" two-line form. */
        transcript_log(app, tr("[工具] "));
        transcript_log(app, status->str);
        transcript_log(app, "\n");
        if (body) {
            transcript_log(app, "  ");
            transcript_log(app, body->str);
            transcript_log(app, "\n");
        }

        /* Single bubble: status line + optional result body. */
        GString *bubble = g_string_new(status->str);
        if (body) {
            g_string_append_c(bubble, '\n');
            g_string_append(bubble, body->str);
        }
        chat_add_tool_bubble(app, phase, bubble->str);

        g_string_free(bubble, TRUE);
        if (body)
            g_string_free(body, TRUE);
        g_string_free(status, TRUE);
    } else if (g_strcmp0(type, "auto_retry_start") == 0) {
        const char *em = pi_json_obj_get_string(record, "errorMessage");
        gint64 attempt = pi_json_obj_get_int(record, "attempt", 0);
        gint64 max = pi_json_obj_get_int(record, "maxAttempts", 0);
        char *line = g_strdup_printf(
            T("[重试 %" G_GINT64_FORMAT "/%" G_GINT64_FORMAT "] %s\n",
              "[Retry %" G_GINT64_FORMAT "/%" G_GINT64_FORMAT "] %s\n"),
            attempt, max, em ? em : "");
        append_transcript(app, line);
        g_free(line);
    } else if (g_strcmp0(type, "compaction_start") == 0) {
        append_transcript(app, tr("[压缩上下文...]\n"));
    } else if (g_strcmp0(type, "compaction_end") == 0) {
        const char *em = pi_json_obj_get_string(record, "errorMessage");
        if (em) {
            append_transcript(app, tr("[压缩失败] "));
            append_transcript(app, em);
            append_transcript(app, "\n");
        } else {
            append_transcript(app, tr("[上下文压缩完成]\n"));
        }
    } else if (g_strcmp0(type, "extension_error") == 0) {
        const char *em = pi_json_obj_get_string(record, "error");
        append_transcript(app, tr("[扩展错误] "));
        append_transcript(app, em ? em : "?");
        append_transcript(app, "\n");
    } else if (g_strcmp0(type, "extension_ui_request") == 0) {
        if (app->ext_ui)
            extension_ui_handle_request(app->ext_ui, record);
    } else if (g_strcmp0(type, "bash_execution_update") == 0) {
        const char *id = pi_json_obj_get_string(record, "id");
        const char *delta = pi_json_obj_get_string(record, "delta");
        if (app->bash_panel)
            bash_panel_handle_update(app->bash_panel, id, delta);
    }
    schedule_refresh(app);
}

static void on_client_exit(gboolean normal, int exit_code, int signal_num,
                           gpointer user_data)
{
    App *app = user_data;
    char *line;
    if (normal)
        line = g_strdup_printf(tr("\n[PI 进程退出，退出码 %d]\n"), exit_code);
    else
        line = g_strdup_printf(tr("\n[PI 进程被信号 %d 终止]\n"), signal_num);
    append_transcript(app, line);
    if (g_getenv("ADA_DEBUG"))
        g_printerr("ADA_DEBUG: pi exited normal=%d code=%d signal=%d stderr=%s\n",
                   normal, exit_code, signal_num,
                   pi_client_stderr_log(app->client) ? pi_client_stderr_log(app->client) : "");
    if (!normal || exit_code != 0) {
        const char *se = app->client ? pi_client_stderr_log(app->client) : NULL;
        if (se && *se) {
            append_transcript(app, tr("[PI 错误输出]\n"));
            append_transcript(app, se);
            if (se[strlen(se) - 1] != '\n')
                append_transcript(app, "\n");
        }
    }
    g_free(line);
    if (app->state && app->session_file &&
        pi_session_state_session_file(app->state))
        g_string_assign(app->session_file, pi_session_state_session_file(app->state));
    if (app->ext_ui)
        extension_ui_cancel_all(app->ext_ui);
    app->assistant_live = FALSE;
    app->process_exited = TRUE;
    if (app->restart_button)
        gtk_widget_set_sensitive(GTK_WIDGET(app->restart_button), TRUE);
    if (app->status_label)
        gtk_label_set_text(app->status_label, tr("已退出"));
    if (app->send_button)
        gtk_widget_set_sensitive(GTK_WIDGET(app->send_button), FALSE);
    if (app->stop_button)
        gtk_widget_set_sensitive(GTK_WIDGET(app->stop_button), FALSE);
    schedule_refresh(app);
}

#define SCROLL_BOTTOM_MAX_RETRIES 40
#define SCROLL_BOTTOM_INTERVAL_MS 25

static gboolean scroll_to_bottom_cb(gpointer user_data)
{
    App *app = user_data;
    if (!app || app->closing || app->sh->exiting || !app->chat_scroll) {
        if (app) {
            app->scroll_id = 0;
            app->scroll_retry_count = 0;
            app->scroll_stable_ticks = 0;
        }
        return G_SOURCE_REMOVE;
    }
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(app->chat_scroll);
    if (!adj) {
        app->scroll_id = 0;
        app->scroll_retry_count = 0;
        app->scroll_stable_ticks = 0;
        return G_SOURCE_REMOVE;
    }
    double upper = gtk_adjustment_get_upper(adj);
    double page = gtk_adjustment_get_page_size(adj);
    double lower = gtk_adjustment_get_lower(adj);
    double target = upper - page;
    if (target < lower)
        target = lower;
    /* Keep scroll_id set while changing the adjustment so the
     * value-changed handler knows this is our own scroll and does not
     * clear stick_bottom against a stale layout. */
    gtk_adjustment_set_value(adj, target);
    double now = gtk_adjustment_get_value(adj);
    app->stick_bottom = TRUE;

    gboolean stable = app->scroll_retry_count > 0 &&
                      fabs(app->scroll_last_target - target) < 0.5 &&
                      fabs(now - target) < 0.5;
    if (stable)
        app->scroll_stable_ticks++;
    else
        app->scroll_stable_ticks = 0;
    app->scroll_last_target = target;
    if (app->scroll_stable_ticks >= 3 ||
        app->scroll_retry_count >= SCROLL_BOTTOM_MAX_RETRIES) {
        app->scroll_id = 0;
        app->scroll_retry_count = 0;
        app->scroll_stable_ticks = 0;
        return G_SOURCE_REMOVE;
    }
    app->scroll_retry_count++;
    app->scroll_id = g_timeout_add(SCROLL_BOTTOM_INTERVAL_MS,
                                   scroll_to_bottom_cb, app);
    return G_SOURCE_REMOVE;
}

static void chat_scroll_to_bottom_later(App *app)
{
    if (!app || !app->chat_scroll || app->closing || app->sh->exiting)
        return;
    app->stick_bottom = TRUE;
    app->scroll_retry_count = 0;
    app->scroll_stable_ticks = 0;
    if (app->scroll_id)
        return;
    app->scroll_id = g_timeout_add(0, scroll_to_bottom_cb, app);
}

static void on_chat_vadj_changed(GtkAdjustment *adj, gpointer user_data)
{
    App *app = user_data;
    double upper = gtk_adjustment_get_upper(adj);
    if (app->prepend_pending) {
        double delta = upper - app->prepend_last_upper;
        if (delta > 0.5) {
            app->prepend_last_upper = upper;
            gtk_adjustment_set_value(adj,
                gtk_adjustment_get_value(adj) + delta);
        }
    }
    if (!app->stick_bottom)
        return;
    double target = upper - gtk_adjustment_get_page_size(adj);
    double lower = gtk_adjustment_get_lower(adj);
    if (target < lower)
        target = lower;
    if (fabs(gtk_adjustment_get_value(adj) - target) > 0.5)
        gtk_adjustment_set_value(adj, target);
}

static void on_chat_vadj_value_changed(GtkAdjustment *adj, gpointer user_data)
{
    App *app = user_data;
    if (!app->chat_scroll)
        return;
    (void)adj;
    GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(app->chat_scroll);
    double value = gtk_adjustment_get_value(v);
    double upper = gtk_adjustment_get_upper(v);
    double page = gtk_adjustment_get_page_size(v);
    double lower = gtk_adjustment_get_lower(v);
    if (app->scroll_id) {
        app->stick_bottom = TRUE;
        return;
    }
    if (app->prepend_pending) {
        app->stick_bottom = FALSE;
        return;
    }
    app->stick_bottom = (value + page >= upper - 8.0);
    if (!app->stick_bottom && !app->history_suppress_top_load &&
        !app->history_limit_reached && app->history_cursor &&
        !ada_history_cursor_eof(app->history_cursor) &&
        value <= lower + 80.0) {
        history_load_older(app);
    }
}

static gboolean refresh_cb(gpointer user_data)
{
    App *app = user_data;
    app->refresh_id = 0;
    if (!app || app->closing || app->sh->exiting)
        return G_SOURCE_REMOVE;
    tab_update_title(app);
    if (!app->chat_box)
        return G_SOURCE_REMOVE;

    App *a = app;
    GtkAdjustment *adj = a->chat_scroll
        ? gtk_scrolled_window_get_vadjustment(a->chat_scroll) : NULL;
    gboolean was_at_bottom = TRUE;
    if (adj) {
        double value = gtk_adjustment_get_value(adj);
        double upper = gtk_adjustment_get_upper(adj);
        double page = gtk_adjustment_get_page_size(adj);
        was_at_bottom = (value + page >= upper - 8.0);
    }

    if (a->assistant_live && a->state) {
        const char *text = pi_session_state_stream_text(a->state);
        const char *thinking = pi_session_state_stream_thinking(a->state);
        gboolean has_text = text && *text;
        gboolean has_thinking = thinking && *thinking;
        if (has_text || has_thinking) {
            if (!a->stream_bubble) {
                a->stream_bubble = chat_add_assistant_bubble(
                    a, NULL, NULL, &a->stream_thinking_expander,
                    &a->stream_thinking_label, &a->stream_text_label);
            }
            if (a->stream_thinking_label)
                set_label_text_if_changed(a->stream_thinking_label,
                                          has_thinking ? thinking : "");
            if (a->stream_thinking_expander)
                gtk_widget_set_visible(a->stream_thinking_expander, has_thinking);
            if (a->stream_text_label)
                markdown_view_set_markdown(a->stream_text_label,
                                           has_text ? text : "",
                                           markdown_link_activate, a);
            if (a->stream_text_label)
                gtk_widget_set_visible(a->stream_text_label, has_text);
        }
    } else if (a->stream_bubble) {
        /* Aborted/stopped before message_end: keep partial bubble as-is. */
        chat_commit_stream(a);
    }

    gboolean follow_bottom = a->stick_bottom || was_at_bottom;
    a->stick_bottom = follow_bottom;
    if (follow_bottom)
        chat_scroll_to_bottom_later(a);

    if (a->state && a->status_label) {
        const char *status = a->process_exited
            ? tr("已退出") : pi_session_state_status_name(a->state);
        GString *lbl = g_string_new(status);
        if (pi_session_state_is_compacting(a->state))
            g_string_append(lbl, " (compacting)");
        gint64 pending = (gint64)pi_session_state_pending_message_count(a->state);
        if (pending > 0)
            g_string_append_printf(lbl, " queued=%" G_GINT64_FORMAT, pending);
        const char *err = pi_session_state_last_error(a->state);
        if (err && *err) {
            g_string_append(lbl, " | ");
            char *clean = sanitize_console_text(err);
            append_utf8_truncated(lbl, clean, 120);
            g_free(clean);
        }
        if (a->ext_status_text && *a->ext_status_text) {
            g_string_append(lbl, " | ");
            append_utf8_truncated(lbl, a->ext_status_text, 120);
        }
        gtk_label_set_text(a->status_label, lbl->str);
        g_string_free(lbl, TRUE);
    }

    if (a->stop_button)
        gtk_widget_set_sensitive(
            GTK_WIDGET(a->stop_button),
            a->client && pi_client_is_running(a->client) && a->state &&
                pi_session_state_status(a->state) == PI_AGENT_RUNNING);
    update_cwd_button(a);
    if (a->restart_button)
        gtk_widget_set_sensitive(GTK_WIDGET(a->restart_button),
                                 !a->sh->exiting &&
                                 (!a->client || !pi_client_is_running(a->client)));
    if (a->send_button) {
        gsize queued = a->client ? pi_client_pending_write(a->client) : 0;
        gsize maxq = a->client ? pi_client_max_write_queue(a->client) : 0;
        gboolean full = maxq > 0 && queued > maxq / 2;
        gtk_widget_set_sensitive(GTK_WIDGET(a->send_button),
                                 !a->sh->exiting && a->client &&
                                 pi_client_is_running(a->client) && !full);
    }
    return G_SOURCE_REMOVE;
}

static void schedule_refresh(App *app)
{
    if (!app || app->sh->exiting || app->closing || app->refresh_id)
        return;
    /* Coalesce streaming deltas; an idle callback can still fire once per
     * pipe chunk, which re-lays out a very long label too often. */
    app->refresh_id = g_timeout_add(20, refresh_cb, app);
}

static gboolean notice_timeout_cb(gpointer user_data)
{
    App *app = user_data;
    app->notice_timeout_id = 0;
    if (app->notice_label) {
        gtk_label_set_text(app->notice_label, "");
        gtk_widget_set_visible(GTK_WIDGET(app->notice_label), FALSE);
    }
    return G_SOURCE_REMOVE;
}

static void show_notice(App *app, const char *text, gboolean is_error)
{
    if (!app)
        return;
    if (!app->notice_label && app->sh && app->sh->active_tab)
        app = app->sh->active_tab;
    if (!app || !app->notice_label || !text || !*text)
        return;
    char *clean = sanitize_console_text(text);
    if (!clean || !*clean) {
        g_free(clean);
        return;
    }
    gtk_label_set_text(app->notice_label, clean);
    gtk_widget_set_tooltip_text(GTK_WIDGET(app->notice_label), clean);
    if (is_error)
        gtk_widget_add_css_class(GTK_WIDGET(app->notice_label), "error");
    else
        gtk_widget_remove_css_class(GTK_WIDGET(app->notice_label), "error");
    gtk_widget_set_visible(GTK_WIDGET(app->notice_label), TRUE);
    if (app->notice_timeout_id)
        g_source_remove(app->notice_timeout_id);
    app->notice_timeout_id = g_timeout_add(6000, notice_timeout_cb, app);
    g_free(clean);
}

static void show_error_line(App *app, const char *prefix, const char *error)
{
    char *msg = g_strdup_printf("%s：%s", prefix ? prefix : tr("错误"),
                                error ? error : tr("未知错误"));
    show_notice(app, msg, TRUE);
    g_free(msg);
    schedule_refresh(app);
}

static void on_abort_bash_resp(gboolean success, const char *command,
                               const char *error, JsonNode *data,
                               gpointer user_data)
{
    App *app = user_data;
    (void)command;
    (void)data;
    if (app && !app->sh->exiting && !success)
        show_error_line(app, tr("中止 bash"), error);
}

static void on_bash_response(gboolean success, const char *command,
                             const char *error, JsonNode *data,
                             gpointer user_data)
{
    App *app = user_data;
    (void)command;
    if (!app || app->sh->exiting || !app->bash_panel)
        return;
    bash_panel_handle_response(app->bash_panel, NULL, success, error, data);
}

static char *bash_panel_send_from_app(const char *command,
                                      gboolean exclude_from_context,
                                      gpointer user_data)
{
    App *app = user_data;
    if (!app || app->sh->exiting || !app->client ||
        !pi_client_is_running(app->client))
        return NULL;
    char *id = NULL;
    if (!pi_client_bash(app->client, command, exclude_from_context, 0,
                        on_bash_response, app, NULL, &id))
        return NULL;
    return id;
}

static void bash_panel_abort_from_app(gpointer user_data)
{
    App *app = user_data;
    if (!app || app->sh->exiting || !app->client ||
        !pi_client_is_running(app->client))
        return;
    pi_client_abort_bash(app->client, 10000, on_abort_bash_resp, app, NULL);
}

static gboolean dialog_was_cancelled(const GError *err)
{
    if (!err)
        return FALSE;
    if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return TRUE;
    if (err->domain == GTK_DIALOG_ERROR &&
        err->code == GTK_DIALOG_ERROR_DISMISSED)
        return TRUE;
    return FALSE;
}

static void on_state_resp(gboolean success, const char *command, const char *error,
                          JsonNode *data, gpointer user_data)
{
    App *app = user_data;
    gint64 perf_t0 = ada_perf_now_ms();
    (void)command;
    if (!success) {
        if (app->switch_syncing) {
            guint gen = app->session_generation;
            rollback_switch_view(app, gen);
        }
        show_error_line(app, "get_state", error);
        return;
    }
    if (data && app->state)
        pi_session_state_update_state_data(app->state, data);
    gboolean load_tail = FALSE;
    if (app->state && pi_session_state_session_file(app->state) && app->session_file) {
        const char *sf = pi_session_state_session_file(app->state);
        g_string_assign(app->session_file, sf);
        if (sf && *sf && g_strcmp0(app->view_session_path, sf) != 0) {
            g_free(app->view_session_path);
            app->view_session_path = g_strdup(sf);
            load_tail = TRUE;
        }
    }
    if (load_tail && app->view_session_path) {
        app->session_generation++;
        history_show_tail(app, app->view_session_path, app->session_generation);
    }
    if (app->sh->pending_fork_delete_path) {
        char *old_path = app->sh->pending_fork_delete_path;
        app->sh->pending_fork_delete_path = NULL;
        const char *sf = app->state
            ? pi_session_state_session_file(app->state) : NULL;
        gboolean forked = sf && *sf && g_strcmp0(sf, old_path) != 0 &&
                          g_file_test(sf, G_FILE_TEST_IS_REGULAR);
        if (forked) {
            AdaSessionInfo *old_info = find_session_by_path(app, old_path);
            if (old_info) {
                if (!ada_session_delete(old_info)) {
                    show_error_line(app, tr("删除旧会话"),
                                    tr("删除旧会话文件失败"));
                }
                sessions_reload(app);
            }
        } else {
            show_error_line(app, tr("在其它目录继续"),
                            tr("派生会话未生成，已保留原会话"));
        }
        g_free(old_path);
    }
    /* Select current model in dropdown without triggering set_model. */
    if (app->model_dropdown && app->models && pi_session_state_model_id(app->state)) {
        app->populating_models = TRUE;
        for (guint i = 0; i < app->models->len; i++) {
            ModelInfo *m = g_ptr_array_index(app->models, i);
            if (g_strcmp0(m->id, pi_session_state_model_id(app->state)) == 0 &&
                g_strcmp0(m->provider, pi_session_state_provider(app->state)) == 0) {
                gtk_drop_down_set_selected(app->model_dropdown, i);
                break;
            }
        }
        app->populating_models = FALSE;
    }
    sync_thinking_dropdown(app);
    sync_state_checks(app);
    update_session_meta(app);
    update_session_current_row(app);
    ada_perf_log("state.update_row", perf_t0);
    if (app->switch_syncing) {
        app->switch_syncing = FALSE;
        g_clear_pointer(&app->switch_prev_path, g_free);
        g_clear_pointer(&app->switch_prev_cwd, g_free);
        if (app->notice_timeout_id) {
            g_source_remove(app->notice_timeout_id);
            app->notice_timeout_id = 0;
        }
        if (app->notice_label) {
            gtk_label_set_text(app->notice_label, "");
            gtk_widget_set_visible(GTK_WIDGET(app->notice_label), FALSE);
        }
    }
    apply_pending_rename(app);
    schedule_refresh(app);
}

static void on_models_resp(gboolean success, const char *command, const char *error,
                           JsonNode *data, gpointer user_data)
{
    App *app = user_data;
    (void)command;
    if (!success) {
        show_error_line(app, "get_available_models", error);
        return;
    }
    if (!data || JSON_NODE_TYPE(data) != JSON_NODE_OBJECT)
        return;
    JsonObject *obj = json_node_get_object(data);
    JsonNode *mn = json_object_has_member(obj, "models")
        ? json_object_get_member(obj, "models") : NULL;
    if (!mn || JSON_NODE_TYPE(mn) != JSON_NODE_ARRAY)
        return;
    JsonArray *arr = json_node_get_array(mn);
    guint n = json_array_get_length(arr);

    g_ptr_array_set_size(app->models, 0);
    GtkStringList *list = gtk_string_list_new(NULL);
    for (guint i = 0; i < n; i++) {
        JsonNode *item = json_array_get_element(arr, i);
        if (!item || JSON_NODE_TYPE(item) != JSON_NODE_OBJECT)
            continue;
        JsonObject *mo = json_node_get_object(item);
        const char *id = pi_json_obj_get_string(mo, "id");
        const char *provider = pi_json_obj_get_string(mo, "provider");
        const char *name = pi_json_obj_get_string(mo, "name");
        if (!id)
            continue;
        ModelInfo *m = g_new0(ModelInfo, 1);
        m->id = g_strdup(id);
        m->provider = g_strdup(provider ? provider : "");
        m->name = g_strdup(name ? name : id);
        g_ptr_array_add(app->models, m);
        char *label = g_strdup_printf("%s (%s/%s)", m->name, m->provider, m->id);
        gtk_string_list_append(list, label);
        g_free(label);
    }

    app->populating_models = TRUE;
    gtk_drop_down_set_model(app->model_dropdown, G_LIST_MODEL(list));
    g_object_unref(list);
    /* Re-select current model if known. */
    if (pi_session_state_model_id(app->state)) {
        for (guint i = 0; i < app->models->len; i++) {
            ModelInfo *m = g_ptr_array_index(app->models, i);
            if (g_strcmp0(m->id, pi_session_state_model_id(app->state)) == 0) {
                gtk_drop_down_set_selected(app->model_dropdown, i);
                break;
            }
        }
    }
    app->populating_models = FALSE;
    schedule_refresh(app);
}

static void request_thinking_levels(App *app)
{
    if (!app || !app->client || !pi_client_is_running(app->client))
        return;
    pi_client_request(app->client, "get_available_thinking_levels", NULL, 10000,
                      on_thinking_levels_resp, app, NULL);
}

static void on_set_model_resp(gboolean success, const char *command, const char *error,
                              JsonNode *data, gpointer user_data)
{
    App *app = user_data;
    (void)command;
    (void)data;
    if (!success) {
        show_error_line(app, "set_model", error);
        /* Reselect actual model */
        if (pi_session_state_model_id(app->state)) {
            for (guint i = 0; i < app->models->len; i++) {
                ModelInfo *m = g_ptr_array_index(app->models, i);
                if (g_strcmp0(m->id, pi_session_state_model_id(app->state)) == 0 &&
                    g_strcmp0(m->provider, pi_session_state_provider(app->state)) == 0) {
                    app->populating_models = TRUE;
                    gtk_drop_down_set_selected(app->model_dropdown, i);
                    app->populating_models = FALSE;
                    break;
                }
            }
        }
    } else if (app->client && pi_client_is_running(app->client)) {
        /* A new model can have a completely different set of thinking levels. */
        pi_client_request(app->client, "get_state", NULL, 10000,
                          on_state_resp, app, NULL);
        request_thinking_levels(app);
    }
    schedule_refresh(app);
}

static void set_config_string(char **dst, const char *src)
{
    if (!src || !*src)
        return;
    if (g_strcmp0(*dst, src) == 0)
        return;
    g_free(*dst);
    *dst = g_strdup(src);
}

static void sync_thinking_dropdown(App *app)
{
    if (!app->thinking_dropdown || !app->state || !app->thinking_levels)
        return;
    const char *level = pi_session_state_thinking_level(app->state);
    if (!level || !*level)
        return;
    app->populating_thinking = TRUE;
    gboolean found = FALSE;
    for (guint i = 0; i < app->thinking_levels->len; i++) {
        if (g_strcmp0(g_ptr_array_index(app->thinking_levels, i), level) == 0) {
            gtk_drop_down_set_selected(app->thinking_dropdown, i);
            found = TRUE;
            break;
        }
    }
    if (!found && app->thinking_levels->len > 0) {
        guint pick = 0;
        for (guint i = 0; i < app->thinking_levels->len; i++) {
            if (g_strcmp0(g_ptr_array_index(app->thinking_levels, i), "off") == 0) {
                pick = i;
                break;
            }
        }
        gtk_drop_down_set_selected(app->thinking_dropdown, pick);
    }
    app->populating_thinking = FALSE;
}

static void sync_state_checks(App *app)
{
    if (!app->state)
        return;
    app->populating_checks = TRUE;
    if (app->auto_compact_check)
        gtk_check_button_set_active(app->auto_compact_check,
                                    pi_session_state_auto_compaction(app->state));
    if (app->auto_retry_check)
        gtk_check_button_set_active(app->auto_retry_check,
                                    pi_session_state_auto_retry(app->state));
    app->populating_checks = FALSE;
}

static void on_thinking_levels_resp(gboolean success, const char *command,
                                    const char *error, JsonNode *data,
                                    gpointer user_data)
{
    App *app = user_data;
    (void)command;
    if (!success) {
        show_error_line(app, "get_available_thinking_levels", error);
        return;
    }
    if (!data || JSON_NODE_TYPE(data) != JSON_NODE_OBJECT)
        return;
    JsonObject *obj = json_node_get_object(data);
    JsonNode *ln = json_object_has_member(obj, "levels")
        ? json_object_get_member(obj, "levels") : NULL;
    if (!ln || JSON_NODE_TYPE(ln) != JSON_NODE_ARRAY)
        return;
    JsonArray *arr = json_node_get_array(ln);
    guint n = json_array_get_length(arr);
    g_ptr_array_set_size(app->thinking_levels, 0);
    GtkStringList *list = gtk_string_list_new(NULL);
    for (guint i = 0; i < n; i++) {
        JsonNode *item = json_array_get_element(arr, i);
        if (!item || JSON_NODE_TYPE(item) != JSON_NODE_VALUE ||
            json_node_get_value_type(item) != G_TYPE_STRING)
            continue;
        const char *lvl = json_node_get_string(item);
        if (!lvl || !*lvl)
            continue;
        /* Deduplicate */
        gboolean dup = FALSE;
        for (guint j = 0; j < app->thinking_levels->len; j++) {
            if (g_strcmp0(g_ptr_array_index(app->thinking_levels, j), lvl) == 0) {
                dup = TRUE;
                break;
            }
        }
        if (dup)
            continue;
        g_ptr_array_add(app->thinking_levels, g_strdup(lvl));
        gtk_string_list_append(list, lvl);
    }
    if (app->thinking_levels->len == 0) {
        g_ptr_array_add(app->thinking_levels, g_strdup("off"));
        gtk_string_list_append(list, "off");
    }
    app->populating_thinking = TRUE;
    gtk_drop_down_set_model(app->thinking_dropdown, G_LIST_MODEL(list));
    g_object_unref(list);
    app->populating_thinking = FALSE;
    if (app->thinking_dropdown)
        gtk_widget_set_tooltip_text(GTK_WIDGET(app->thinking_dropdown),
                                    tr("当前模型支持的思考等级"));
    sync_thinking_dropdown(app);
}

static void on_set_thinking_resp(gboolean success, const char *command,
                                 const char *error, JsonNode *data,
                                 gpointer user_data)
{
    App *app = user_data;
    (void)command;
    (void)data;
    if (!success) {
        show_error_line(app, "set_thinking_level", error);
        sync_thinking_dropdown(app);
        return;
    }
    set_config_string(&app->sh->config.thinking_level, app->pending_thinking_level);
    g_clear_pointer(&app->pending_thinking_level, g_free);
    sync_thinking_dropdown(app);
    schedule_refresh(app);
}

static void on_thinking_selected(GObject *object, GParamSpec *pspec,
                                 gpointer user_data)
{
    (void)object;
    (void)pspec;
    App *app = user_data;
    if (app->populating_thinking || !app->thinking_dropdown || !app->thinking_levels)
        return;
    guint idx = gtk_drop_down_get_selected(app->thinking_dropdown);
    if (idx >= app->thinking_levels->len)
        return;
    const char *level = g_ptr_array_index(app->thinking_levels, idx);
    if (!level || !app->client || !pi_client_is_running(app->client))
        return;
    g_clear_pointer(&app->pending_thinking_level, g_free);
    app->pending_thinking_level = g_strdup(level);
    JsonObject *payload = json_object_new();
    json_object_set_string_member(payload, "level", level);
    pi_client_request(app->client, "set_thinking_level", payload, 30000,
                      on_set_thinking_resp, app, NULL);
    json_object_unref(payload);
}

static void on_toggle_resp(gboolean success, const char *command, const char *error,
                           JsonNode *data, gpointer user_data)
{
    App *app = user_data;
    (void)data;
    if (!success)
        show_error_line(app, command ? command : "toggle", error);
    sync_state_checks(app);
    schedule_refresh(app);
}

static void on_auto_compact_toggled(GObject *object, GParamSpec *pspec,
                                    gpointer user_data)
{
    (void)pspec;
    App *app = user_data;
    if (app->populating_checks || !app->client ||
        !pi_client_is_running(app->client))
        return;
    gboolean enabled = gtk_check_button_get_active(GTK_CHECK_BUTTON(object));
    JsonObject *payload = json_object_new();
    json_object_set_boolean_member(payload, "enabled", enabled);
    pi_client_request(app->client, "set_auto_compaction", payload, 30000,
                      on_toggle_resp, app, NULL);
    json_object_unref(payload);
}

static void on_auto_retry_toggled(GObject *object, GParamSpec *pspec,
                                  gpointer user_data)
{
    (void)pspec;
    App *app = user_data;
    if (app->populating_checks || !app->client ||
        !pi_client_is_running(app->client))
        return;
    gboolean enabled = gtk_check_button_get_active(GTK_CHECK_BUTTON(object));
    JsonObject *payload = json_object_new();
    json_object_set_boolean_member(payload, "enabled", enabled);
    pi_client_request(app->client, "set_auto_retry", payload, 30000,
                      on_toggle_resp, app, NULL);
    json_object_unref(payload);
}

static void on_stats_resp(gboolean success, const char *command, const char *error,
                          JsonNode *data, gpointer user_data)
{
    App *app = user_data;
    (void)command;
    if (!success) {
        show_error_line(app, "get_session_stats", error);
        return;
    }
    if (!data || JSON_NODE_TYPE(data) != JSON_NODE_OBJECT)
        return;
    JsonObject *obj = json_node_get_object(data);
    JsonNode *tn = json_object_has_member(obj, "tokens")
        ? json_object_get_member(obj, "tokens") : NULL;
    JsonObject *to = (tn && JSON_NODE_TYPE(tn) == JSON_NODE_OBJECT)
        ? json_node_get_object(tn) : NULL;
    gint64 total = pi_json_obj_get_int(to, "total", 0);
    gint64 input = pi_json_obj_get_int(to, "input", 0);
    gint64 output = pi_json_obj_get_int(to, "output", 0);
    double cost = 0.0;
    if (json_object_has_member(obj, "cost")) {
        JsonNode *cn = json_object_get_member(obj, "cost");
        if (cn && JSON_NODE_TYPE(cn) == JSON_NODE_VALUE)
            cost = json_node_get_double(cn);
    }
    g_string_printf(app->stats_text,
                    "tok %" G_GINT64_FORMAT " (in %" G_GINT64_FORMAT
                    " / out %" G_GINT64_FORMAT ") · $%.4f",
                    total, input, output, cost);
    JsonNode *ctxn = json_object_has_member(obj, "contextUsage")
        ? json_object_get_member(obj, "contextUsage") : NULL;
    if (ctxn && JSON_NODE_TYPE(ctxn) == JSON_NODE_OBJECT) {
        JsonObject *co = json_node_get_object(ctxn);
        double pct = 0.0;
        if (json_object_has_member(co, "percent")) {
            JsonNode *pn = json_object_get_member(co, "percent");
            if (pn && JSON_NODE_TYPE(pn) == JSON_NODE_VALUE)
                pct = json_node_get_double(pn);
        }
        if (pct > 0.0)
            g_string_append_printf(app->stats_text, " · ctx %.0f%%", pct);
    }
    if (app->stats_label)
        gtk_label_set_text(app->stats_label, app->stats_text->str);
    schedule_refresh(app);
}

static void request_session_stats(App *app)
{
    if (!app || !app->client || !pi_client_is_running(app->client))
        return;
    pi_client_request(app->client, "get_session_stats", NULL, 10000,
                      on_stats_resp, app, NULL);
}

static void on_commands_resp(gboolean success, const char *command, const char *error,
                             JsonNode *data, gpointer user_data)
{
    App *app = user_data;
    (void)command;
    if (!success) {
        show_error_line(app, "get_commands", error);
        return;
    }
    if (!data || JSON_NODE_TYPE(data) != JSON_NODE_OBJECT)
        return;
    JsonObject *obj = json_node_get_object(data);
    JsonNode *cn = json_object_has_member(obj, "commands")
        ? json_object_get_member(obj, "commands") : NULL;
    if (!cn || JSON_NODE_TYPE(cn) != JSON_NODE_ARRAY)
        return;
    g_ptr_array_set_size(app->command_names, 0);
    JsonArray *arr = json_node_get_array(cn);
    guint n = json_array_get_length(arr);
    for (guint i = 0; i < n; i++) {
        JsonNode *item = json_array_get_element(arr, i);
        if (!item || JSON_NODE_TYPE(item) != JSON_NODE_OBJECT)
            continue;
        const char *name = pi_json_obj_get_string(json_node_get_object(item), "name");
        if (name && *name)
            g_ptr_array_add(app->command_names, g_strdup(name));
    }
}

static void request_commands(App *app)
{
    if (!app || !app->client || !pi_client_is_running(app->client))
        return;
    pi_client_request(app->client, "get_commands", NULL, 10000,
                      on_commands_resp, app, NULL);
}

static void on_new_session_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    if (!app || app->sh->exiting)
        return;
    const char *cwd = app->current_cwd;
    if ((!cwd || !*cwd) && app->sh->active_tab)
        cwd = app->sh->active_tab->current_cwd;
    GtkFileDialog *dlg = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dlg, tr("选择新会话的工作目录"));
    if (cwd && *cwd && g_file_test(cwd, G_FILE_TEST_IS_DIR)) {
        GFile *initial = g_file_new_for_path(cwd);
        gtk_file_dialog_set_initial_folder(dlg, initial);
        g_object_unref(initial);
    }
    gtk_file_dialog_select_folder(dlg, app->sh->window, NULL,
                                  on_new_dir_chosen, async_ctx_new(app));
    g_object_unref(dlg);
}

static void on_prompt_resp(gboolean success, const char *command, const char *error,
                           JsonNode *data, gpointer user_data)
{
    App *app = user_data;
    (void)command;
    if (!success) {
        show_error_line(app, "prompt", error);
        return;
    }
    if (data && JSON_NODE_TYPE(data) == JSON_NODE_OBJECT) {
        JsonObject *o = json_node_get_object(data);
        const char *disp = pi_json_obj_get_string(o, "disposition");
        if (g_strcmp0(disp, "handled") == 0) {
            /* No agent run will start; nothing to wait for. */
            app->assistant_live = FALSE;
        }
    }
    schedule_refresh(app);
}

static void on_abort_resp(gboolean success, const char *command, const char *error,
                          JsonNode *data, gpointer user_data)
{
    App *app = user_data;
    (void)command;
    (void)data;
    if (!success)
        show_error_line(app, "abort", error);
    schedule_refresh(app);
}

static void on_model_selected(GObject *object, GParamSpec *pspec, gpointer user_data)
{
    (void)object;
    (void)pspec;
    App *app = user_data;
    if (app->populating_models || !app->model_dropdown || !app->models)
        return;
    guint idx = gtk_drop_down_get_selected(app->model_dropdown);
    if (idx >= app->models->len)
        return;
    ModelInfo *m = g_ptr_array_index(app->models, idx);
    JsonObject *payload = json_object_new();
    json_object_set_string_member(payload, "provider", m->provider);
    json_object_set_string_member(payload, "modelId", m->id);
    pi_client_request(app->client, "set_model", payload, 30000,
                      on_set_model_resp, app, NULL);
    json_object_unref(payload);
}

static char *get_input_text(App *app)
{
    GtkTextBuffer *ib = gtk_text_view_get_buffer(app->input_view);
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(ib, &start, &end);
    return gtk_text_buffer_get_text(ib, &start, &end, FALSE);
}

static void input_placeholder_update(App *app)
{
    if (!app || !app->input_placeholder || !app->input_view)
        return;
    GtkTextBuffer *ib = gtk_text_view_get_buffer(app->input_view);
    gboolean empty = gtk_text_buffer_get_char_count(ib) == 0;
    gtk_widget_set_visible(app->input_placeholder, empty);
}

static void on_input_buffer_changed(GtkTextBuffer *buffer, gpointer user_data)
{
    (void)buffer;
    input_placeholder_update(user_data);
}

static void set_input_text(App *app, const char *text)
{
    GtkTextBuffer *ib = gtk_text_view_get_buffer(app->input_view);
    gtk_text_buffer_set_text(ib, text ? text : "", -1);
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(ib, &end);
    gtk_text_buffer_place_cursor(ib, &end);
    input_placeholder_update(app);
}

static void apply_font_size(App *app)
{
    if (!app->sh->css_provider)
        return;
    char *css = g_strdup_printf(
        ".ada-chat-box { font-size: %dpt; }\n"
        ".ada-bubble { border-radius: 12px; padding: 8px 12px; }\n"
        ".ada-bubble-user { background-color: alpha(@theme_selected_bg_color, 0.30); }\n"
        ".ada-bubble-assistant { background-color: alpha(@theme_fg_color, 0.07); }\n"
        ".ada-bubble-tool { background-color: alpha(@theme_fg_color, 0.09); }\n"
        ".ada-bubble-tool-run { background-color: alpha(@theme_selected_bg_color, 0.16); "
        "border-left: 3px solid @theme_selected_bg_color; }\n"
        ".ada-bubble-tool-result { background-color: alpha(@theme_fg_color, 0.09); }\n"
        ".ada-bubble-tool-error { background-color: alpha(@error_color, 0.16); "
        "border-left: 3px solid @error_color; }\n"
        ".ada-bubble-system { background-color: alpha(@theme_fg_color, 0.03); }\n"
        ".ada-bubble-role { font-size: 0.78em; opacity: 0.65; font-weight: 600; }\n"
        ".ada-bubble-tool label { font-family: monospace; font-size: 0.9em; }\n"
        ".ada-tool-expander { margin: 0; }\n"
        ".ada-thinking-expander { margin-top: 1px; }\n"
        ".ada-thinking-text { font-style: italic; opacity: 0.80; }\n"
        ".ada-markdown { margin: 1px 0; }\n"
        ".ada-md-heading { margin-top: 4px; }\n"
        ".ada-md-code { background-color: alpha(@theme_fg_color, 0.07); "
        "border-radius: 6px; padding: 5px 7px; }\n"
        ".ada-md-code-header { min-height: 20px; }\n"
        ".ada-md-code-header button { padding: 1px 4px; min-height: 20px; "
        "min-width: 20px; }\n"
        ".ada-md-code label.monospace { font-family: monospace; font-size: 0.92em; }\n"
        ".ada-md-quote { border-left: 3px solid alpha(@theme_fg_color, 0.30); "
        "padding-left: 8px; opacity: 0.92; }\n"
        ".ada-md-list-marker { min-width: 1.4em; opacity: 0.8; }\n"
        ".ada-md-table { border: 1px solid alpha(@theme_fg_color, 0.15); "
        "border-radius: 4px; padding: 4px 6px; }\n"
        ".ada-md-hr { opacity: 0.35; }\n"
        ".ada-session-row { border-radius: 6px; }\n"
        ".current-session { background-color: alpha(@theme_selected_bg_color, 0.45); "
        "border-left: 3px solid @theme_selected_bg_color; }\n"
        ".current-session label { font-weight: 600; }\n"
        ".ada-session-title { font-weight: 600; }\n"
        ".ada-session-meta { font-size: 0.82em; }\n"
        ".ada-attachment-chip { padding: 4px 6px; border-radius: 8px; "
        "background-color: alpha(@theme_fg_color, 0.08); }\n"
        ".ada-composer-toolbar { margin-top: 2px; }\n"
        ".ada-composer-toolbar button { padding: 2px 8px; min-height: 28px; }\n"
        ".ada-send-button { border: 1px solid alpha(@theme_fg_color, 0.35); "
        "border-radius: 9px; padding: 6px 10px; "
        "background-color: alpha(@theme_selected_bg_color, 0.28); }\n"
        ".ada-send-button:hover { "
        "background-color: alpha(@theme_selected_bg_color, 0.45); }\n"
        ".ada-send-button:disabled { opacity: 0.45; }\n"
        ".ada-input-frame { border: 1px solid alpha(@theme_fg_color, 0.28); "
        "border-radius: 10px; background-color: alpha(@theme_fg_color, 0.04); }\n"
        ".ada-input-frame textview { background-color: transparent; color: @theme_fg_color; }\n"
        ".ada-input-placeholder { opacity: 0.55; }\n"
        ".ada-tab-title { font-weight: 600; }\n"
        "notebook > header { background-color: alpha(@theme_fg_color, 0.04); "
        "border-bottom: 1px solid alpha(@theme_fg_color, 0.12); }\n"
        "notebook > header > tabs > tab { padding: 5px 8px; min-height: 26px; }\n"
        "button.ada-row-action { padding: 2px; min-width: 22px; min-height: 22px; }\n",
        app->sh->font_size);
    gtk_css_provider_load_from_string(app->sh->css_provider, css);
    g_free(css);
}

static void set_font_size(App *app, int size)
{
    if (size < 6)
        size = 6;
    if (size > 40)
        size = 40;
    if (size == app->sh->font_size)
        return;
    app->sh->font_size = size;
    apply_font_size(app);
}

static void history_show(App *app, int pos)
{
    if (!app->input_history || app->input_history->len == 0)
        return;
    if (pos < 0 || pos > (int)app->input_history->len)
        pos = (int)app->input_history->len;
    app->history_pos = pos;
    if (pos == (int)app->input_history->len) {
        set_input_text(app, app->history_draft ? app->history_draft : "");
    } else {
        set_input_text(app, g_ptr_array_index(app->input_history, (guint)pos));
    }
}

static void history_prev(App *app)
{
    if (!app->input_history || app->input_history->len == 0)
        return;
    if (app->history_pos >= (int)app->input_history->len) {
        g_free(app->history_draft);
        app->history_draft = get_input_text(app);
    }
    int pos = app->history_pos;
    if (pos > 0)
        pos--;
    history_show(app, pos);
}

static void history_next(App *app)
{
    if (!app->input_history || app->input_history->len == 0)
        return;
    int pos = app->history_pos;
    if (pos < (int)app->input_history->len)
        pos++;
    history_show(app, pos);
}

static void history_record(App *app, const char *text)
{
    if (!app->input_history || !text || !*text)
        return;
    if (app->input_history->len == 0 ||
        g_strcmp0(g_ptr_array_index(app->input_history,
                                    app->input_history->len - 1), text) != 0) {
        g_ptr_array_add(app->input_history, g_strdup(text));
        if (app->input_history->len > 200)
            g_ptr_array_remove_index(app->input_history, 0);
    }
    app->history_pos = (int)app->input_history->len;
    g_clear_pointer(&app->history_draft, g_free);
}

static void on_send_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    if (!app->client || app->sh->exiting)
        return;
    char *text = get_input_text(app);
    if (!text)
        return;
    gboolean has_images = app->attachments && app->attachments->len > 0;
    if (*text == '\0' && !has_images) {
        g_free(text);
        return;
    }
    char *message_text = g_strdup(*text ? text : tr("请看图片"));

    JsonObject *payload = json_object_new();
    json_object_set_string_member(payload, "message", message_text);
    if (has_images) {
        JsonArray *arr = json_array_new();
        for (guint i = 0; i < app->attachments->len; i++) {
            AdaAttachment *att = g_ptr_array_index(app->attachments, i);
            JsonObject *img = json_object_new();
            json_object_set_string_member(img, "type", "image");
            json_object_set_string_member(img, "data", att->base64);
            json_object_set_string_member(img, "mimeType", att->mime);
            json_array_add_object_element(arr, img);
        }
        JsonNode *node = json_node_new(JSON_NODE_ARRAY);
        json_node_set_array(node, arr);
        json_array_unref(arr);
        json_object_set_member(payload, "images", node);
    }
    if (pi_session_state_status(app->state) == PI_AGENT_RUNNING) {
        /* While running, inject as steering so the agent sees the message in
         * real time: pi delivers it after the current tool calls finish,
         * before the next LLM call. Once the agent is settled/idle we send a
         * plain prompt (no streamingBehavior) which starts a fresh turn. */
        json_object_set_string_member(payload, "streamingBehavior", "steer");
    }
    gboolean ok = pi_client_request(app->client, "prompt", payload, 30000,
                                    on_prompt_resp, app, NULL);
    json_object_unref(payload);

    if (!ok) {
        show_error_line(app, "send", tr("发送队列已满或进程不可用"));
        g_free(text);
        g_free(message_text);
        return;
    }

    set_input_text(app, "");
    if (*text)
        history_record(app, text);
    GString *disp = g_string_new(NULL);
    if (has_images)
        g_string_append(disp, tr("[图片] "));
    g_string_append(disp, message_text);
    chat_add_simple_bubble(app, CHAT_ROLE_USER, disp->str);
    transcript_log(app, "You: ");
    transcript_log(app, disp->str);
    transcript_log(app, "\n\n");
    g_string_free(disp, TRUE);
    clear_attachments(app);
    app->assistant_live = FALSE;
    app->stick_bottom = TRUE;
    chat_scroll_to_bottom_later(app);
    g_free(text);
    g_free(message_text);
    schedule_refresh(app);
}

static void on_stop_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    if (!app->client || !pi_client_is_running(app->client))
        return;
    if (!app->state ||
        pi_session_state_status(app->state) != PI_AGENT_RUNNING)
        return;
    pi_client_abort(app->client, 30000, on_abort_resp, app, NULL);
}

static gboolean try_complete_command(App *app)
{
    if (!app->command_names || app->command_names->len == 0)
        return FALSE;
    char *text = get_input_text(app);
    if (!text) {
        return FALSE;
    }
    if (text[0] != '/' || strchr(text, '\n') || strchr(text, ' ')) {
        g_free(text);
        return FALSE;
    }
    GPtrArray *matches = g_ptr_array_new_with_free_func(g_free);
    for (guint i = 0; i < app->command_names->len; i++) {
        const char *name = g_ptr_array_index(app->command_names, i);
        char *full = g_strdup_printf("/%s", name);
        if (g_str_has_prefix(full, text))
            g_ptr_array_add(matches, full);
        else
            g_free(full);
    }
    if (matches->len == 0) {
        g_ptr_array_free(matches, TRUE);
        g_free(text);
        return FALSE;
    }
    /* Longest common prefix of all matches. */
    const char *first = g_ptr_array_index(matches, 0);
    gsize common = strlen(first);
    for (guint i = 1; i < matches->len; i++) {
        const char *other = g_ptr_array_index(matches, i);
        gsize j = 0;
        while (j < common && first[j] && other[j] && first[j] == other[j])
            j++;
        common = j;
    }
    char *replacement;
    if (common > strlen(text)) {
        replacement = g_strndup(first, common);
    } else if (matches->len == 1) {
        replacement = g_strdup(first);
    } else {
        replacement = g_strdup(first);
    }
    set_input_text(app, replacement);
    g_free(replacement);

    if (matches->len > 1) {
        GString *list = g_string_new(tr("[补全]"));
        for (guint i = 0; i < matches->len && i < 12; i++) {
            g_string_append_printf(list, " %s", (const char *)g_ptr_array_index(matches, i));
        }
        if (matches->len > 12)
            g_string_append(list, " …");
        g_free(app->ext_status_text);
        app->ext_status_text = g_string_free(list, FALSE);
        schedule_refresh(app);
    } else {
        g_clear_pointer(&app->ext_status_text, g_free);
        schedule_refresh(app);
    }
    g_ptr_array_free(matches, TRUE);
    g_free(text);
    return TRUE;
}

static gboolean on_input_key_pressed(GtkEventControllerKey *controller,
                                     guint keyval, guint keycode,
                                     GdkModifierType state, gpointer user_data)
{
    (void)controller;
    (void)keycode;
    App *app = user_data;
    if ((state & GDK_CONTROL_MASK) && keyval == GDK_KEY_Up) {
        history_prev(app);
        return TRUE;
    }
    if ((state & GDK_CONTROL_MASK) && keyval == GDK_KEY_Down) {
        history_next(app);
        return TRUE;
    }
    if ((state & GDK_CONTROL_MASK) &&
        (keyval == GDK_KEY_n || keyval == GDK_KEY_N)) {
        on_new_session_clicked(NULL, app);
        return TRUE;
    }
    if ((state & GDK_CONTROL_MASK) &&
        (keyval == GDK_KEY_l || keyval == GDK_KEY_L)) {
        gtk_widget_grab_focus(GTK_WIDGET(app->input_view));
        return TRUE;
    }
    if (keyval == GDK_KEY_Escape) {
        on_stop_clicked(NULL, app);
        return TRUE;
    }
    if (keyval == GDK_KEY_Tab &&
        (state & (GDK_CONTROL_MASK | GDK_ALT_MASK)) == 0) {
        if (try_complete_command(app))
            return TRUE;
    }
    if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
        if ((state & GDK_SHIFT_MASK) == 0) {
            on_send_clicked(NULL, app);
            return TRUE;
        }
    }
    return FALSE;
}

static void scroll_by(App *app, double dx, double dy)
{
    GtkAdjustment *v = app->chat_scroll
        ? gtk_scrolled_window_get_vadjustment(app->chat_scroll) : NULL;
    if (v)
        gtk_adjustment_set_value(v, gtk_adjustment_get_value(v) + dy);
    GtkAdjustment *h = app->chat_scroll
        ? gtk_scrolled_window_get_hadjustment(app->chat_scroll) : NULL;
    if (h)
        gtk_adjustment_set_value(h, gtk_adjustment_get_value(h) + dx);
}

static gboolean on_chat_key_pressed(GtkEventControllerKey *controller,
                                    guint keyval, guint keycode,
                                    GdkModifierType state, gpointer user_data)
{
    (void)controller;
    (void)keycode;
    App *app = user_data;
    if ((state & (GDK_CONTROL_MASK | GDK_ALT_MASK)) == 0) {
        switch (keyval) {
        case GDK_KEY_a: case GDK_KEY_A:
            scroll_by(app, -40, 0); return TRUE;
        case GDK_KEY_d: case GDK_KEY_D:
            scroll_by(app, 40, 0); return TRUE;
        case GDK_KEY_w: case GDK_KEY_W:
            scroll_by(app, 0, -60); return TRUE;
        case GDK_KEY_s: case GDK_KEY_S:
            scroll_by(app, 0, 60); return TRUE;
        default:
            break;
        }
    }
    if ((state & GDK_CONTROL_MASK) && (keyval == GDK_KEY_c || keyval == GDK_KEY_C)) {
        if (app->chat_box && app->transcript) {
            GdkClipboard *cb = gtk_widget_get_clipboard(app->chat_box);
            gdk_clipboard_set_text(cb, app->transcript->str);
        }
        return TRUE;
    }
    if ((state & GDK_CONTROL_MASK) && (keyval == GDK_KEY_a || keyval == GDK_KEY_A))
        return TRUE;
    return FALSE;
}

static gboolean on_chat_scroll(GtkEventControllerScroll *controller, double dx,
                               double dy, gpointer user_data)
{
    (void)dx;
    App *app = user_data;
    GdkEvent *ev = gtk_event_controller_get_current_event(
        GTK_EVENT_CONTROLLER(controller));
    GdkModifierType mods = ev ? gdk_event_get_modifier_state(ev) : 0;
    if ((mods & GDK_BUTTON2_MASK) || (mods & GDK_CONTROL_MASK)) {
        if (dy > 0)
            set_font_size(app, app->sh->font_size - 1);
        else if (dy < 0)
            set_font_size(app, app->sh->font_size + 1);
        return TRUE;
    }
    return FALSE;
}

static void on_pan_begin(GtkGestureDrag *gesture, double x, double y,
                         gpointer user_data)
{
    (void)gesture;
    (void)x;
    (void)y;
    App *app = user_data;
    GtkAdjustment *v = app->chat_scroll
        ? gtk_scrolled_window_get_vadjustment(app->chat_scroll) : NULL;
    app->pan_start_val = v ? gtk_adjustment_get_value(v) : 0.0;
}

static void on_pan_update(GtkGestureDrag *gesture, double dx, double dy,
                          gpointer user_data)
{
    (void)gesture;
    (void)dx;
    App *app = user_data;
    GtkAdjustment *v = app->chat_scroll
        ? gtk_scrolled_window_get_vadjustment(app->chat_scroll) : NULL;
    if (v)
        gtk_adjustment_set_value(v, app->pan_start_val - dy);
}

static void on_chat_click_released(GtkGestureClick *gesture, int n_press,
                                   double x, double y, gpointer user_data)
{
    (void)gesture;
    (void)n_press;
    (void)x;
    (void)y;
    App *app = user_data;
    GtkAdjustment *vadj = app->chat_scroll
        ? gtk_scrolled_window_get_vadjustment(app->chat_scroll) : NULL;
    double saved = vadj ? gtk_adjustment_get_value(vadj) : 0.0;
    gtk_widget_grab_focus(app->chat_box);
    if (vadj)
        gtk_adjustment_set_value(vadj, saved);
}

static void ext_send_response(const char *id, JsonObject *payload, gpointer user_data)
{
    App *app = user_data;
    if (!app->client || !id)
        return;
    pi_client_send_raw(app->client, payload, id, "extension_ui_response");
}

static void ext_on_notify(const char *message, const char *notify_type, gpointer user_data)
{
    App *app = user_data;
    append_transcript(app, tr("[通知"));
    if (notify_type && *notify_type) {
        append_transcript(app, "/");
        append_transcript(app, notify_type);
    }
    append_transcript(app, "] ");
    char *clean_msg = sanitize_console_text(message);
    append_transcript(app, clean_msg ? clean_msg : "");
    g_free(clean_msg);
    append_transcript(app, "\n");
    schedule_refresh(app);
}

static void ext_on_set_title(const char *title, gpointer user_data)
{
    App *app = user_data;
    char *clean = sanitize_console_text(title);
    if (app->sh->window)
        gtk_window_set_title(app->sh->window,
                             clean && *clean ? clean : tr("派派AI助手"));
    g_free(clean);
}

static void ext_on_set_editor_text(const char *text, gpointer user_data)
{
    App *app = user_data;
    if (!app->input_view)
        return;
    GtkTextBuffer *ib = gtk_text_view_get_buffer(app->input_view);
    gtk_text_buffer_set_text(ib, text ? text : "", -1);
}

static void ext_on_set_status(const char *key, const char *text, gpointer user_data)
{
    App *app = user_data;
    g_free(app->ext_status_text);
    char *clean_text = sanitize_console_text(text);
    char *clean_key = sanitize_console_text(key);
    if (clean_text && *clean_text) {
        if (clean_key && *clean_key)
            app->ext_status_text = g_strdup_printf("%s: %s", clean_key, clean_text);
        else
            app->ext_status_text = g_strdup(clean_text);
    } else {
        app->ext_status_text = NULL;
    }
    g_free(clean_text);
    g_free(clean_key);
    schedule_refresh(app);
}

static void ext_on_dialog_reply(const char *method, const char *value,
                                gboolean cancelled, gpointer user_data)
{
    App *app = user_data;
    append_transcript(app, tr("[扩展对话框] "));
    append_transcript(app, method ? method : "?");
    if (cancelled) {
        append_transcript(app, tr(" 已取消\n"));
    } else if (value) {
        append_transcript(app, " -> ");
        append_truncated(app, value, 300);
        append_transcript(app, "\n");
    } else {
        append_transcript(app, tr(" 已回复\n"));
    }
    schedule_refresh(app);
}

static char *resolve_pi_command(const char *configured)
{
    const char *cmd = (configured && *configured) ? configured : "pi";
    if (strchr(cmd, '/')) {
        return g_strdup(cmd);
    }
    char *found = g_find_program_in_path(cmd);
    if (found)
        return found;

    const char *env_bin = g_getenv("PI_BIN");
    if (env_bin && *env_bin && g_file_test(env_bin, G_FILE_TEST_IS_EXECUTABLE))
        return g_strdup(env_bin);

    static const char *rel_candidates[] = {
        ".app/node/bin/pi",
        ".local/bin/pi",
        ".npm-global/bin/pi",
        ".npm/bin/pi",
        "bin/pi",
        ".pi/bin/pi",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(rel_candidates); i++) {
        char *cand = g_build_filename(g_get_home_dir(), rel_candidates[i], NULL);
        if (g_file_test(cand, G_FILE_TEST_IS_EXECUTABLE))
            return cand;
        g_free(cand);
    }
    static const char *abs_candidates[] = {
        "/usr/local/bin/pi",
        "/usr/bin/pi",
        "/opt/pi/bin/pi",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(abs_candidates); i++) {
        if (g_file_test(abs_candidates[i], G_FILE_TEST_IS_EXECUTABLE))
            return g_strdup(abs_candidates[i]);
    }
    return g_strdup(cmd);
}

static char **build_env_with_path(const char *prepend_dir)
{
    if (!prepend_dir || !*prepend_dir)
        return NULL;
    GPtrArray *env = g_ptr_array_new_with_free_func(g_free);
    gboolean replaced = FALSE;
    extern char **environ;
    for (char **p = environ; p && *p; p++) {
        if (g_str_has_prefix(*p, "PATH=")) {
            const char *old = *p + 5;
            char *nv = old && *old
                ? g_strdup_printf("PATH=%s:%s", prepend_dir, old)
                : g_strdup_printf("PATH=%s", prepend_dir);
            g_ptr_array_add(env, nv);
            replaced = TRUE;
        } else {
            g_ptr_array_add(env, g_strdup(*p));
        }
    }
    if (!replaced)
        g_ptr_array_add(env, g_strdup_printf("PATH=%s", prepend_dir));
    g_ptr_array_add(env, NULL);
    return (char **)g_ptr_array_free(env, FALSE);
}

static void free_env_array(char **envp)
{
    if (!envp)
        return;
    for (char **p = envp; *p; p++)
        g_free(*p);
    g_free(envp);
}

static char **build_pi_argv(App *app, const char *session_file)
{
    gboolean has_session = session_file && *session_file;
    char **argv = g_new0(char *, has_session ? 6 : 4);
    guint i = 0;
    g_clear_pointer(&app->sh->resolved_pi_path, g_free);
    app->sh->resolved_pi_path = resolve_pi_command(app->sh->config.pi_command);
    argv[i++] = g_strdup(app->sh->resolved_pi_path);
    argv[i++] = g_strdup("--mode");
    argv[i++] = g_strdup("rpc");
    if (has_session) {
        argv[i++] = g_strdup("--session");
        argv[i++] = g_strdup(session_file);
    }
    argv[i] = NULL;
    return argv;
}

static char **build_pi_fork_argv(App *app, const char *source_path)
{
    char **argv = g_new0(char *, 7);
    guint i = 0;
    g_clear_pointer(&app->sh->resolved_pi_path, g_free);
    app->sh->resolved_pi_path = resolve_pi_command(app->sh->config.pi_command);
    argv[i++] = g_strdup(app->sh->resolved_pi_path);
    argv[i++] = g_strdup("--mode");
    argv[i++] = g_strdup("rpc");
    argv[i++] = g_strdup("--fork");
    argv[i++] = g_strdup(source_path);
    argv[i] = NULL;
    return argv;
}

static void free_pi_argv(char **argv)
{
    if (!argv)
        return;
    for (char **p = argv; *p; p++)
        g_free(*p);
    g_free(argv);
}

static void apply_pending_rename(App *app)
{
    if (!app || !app->sh->pending_rename_name || app->sh->pending_rename_sent)
        return;
    if (!app->client || !pi_client_is_running(app->client))
        return;
    const char *cur = app->state ? pi_session_state_session_file(app->state) : NULL;
    if (!cur || !*cur)
        return;
    if (app->sh->pending_rename_path &&
        g_strcmp0(app->sh->pending_rename_path, cur) != 0)
        return;
    JsonObject *payload = json_object_new();
    json_object_set_string_member(payload, "name", app->sh->pending_rename_name);
    gboolean ok = pi_client_request(app->client, "set_session_name", payload,
                                    10000, on_rename_session_resp, app, NULL);
    json_object_unref(payload);
    if (ok)
        app->sh->pending_rename_sent = TRUE;
}

static void on_rename_session_resp(gboolean success, const char *command,
                                   const char *error, JsonNode *data,
                                   gpointer user_data)
{
    App *app = user_data;
    (void)command;
    (void)data;
    if (!success)
        show_error_line(app, tr("重命名"), error);
    g_free(app->sh->pending_rename_path);
    g_free(app->sh->pending_rename_name);
    app->sh->pending_rename_path = NULL;
    app->sh->pending_rename_name = NULL;
    app->sh->pending_rename_sent = FALSE;
    sessions_reload(app);
    schedule_refresh(app);
}

static void stop_pi_client(App *app)
{
    if (!app)
        return;
    if (app->bash_panel)
        bash_panel_reset(app->bash_panel);
    if (app->ext_ui)
        extension_ui_cancel_all(app->ext_ui);
    if (app->client) {
        pi_client_shutdown(app->client, 200);
        pi_client_free(app->client);
        app->client = NULL;
        app->state = NULL;
    }
}

static void restart_pi_process(App *app, const char *session_file,
                               const char *cwd)
{
    if (!app || app->sh->exiting)
        return;
    gint64 perf_t0 = ada_perf_now_ms();
    if (app->state && pi_session_state_session_file(app->state)) {
        const char *sf = pi_session_state_session_file(app->state);
        if (sf && *sf)
            g_string_assign(app->session_file, sf);
    }
    stop_pi_client(app);
    ada_perf_log("switch.stop_pi", perf_t0);
    if (cwd && *cwd) {
        g_free(app->current_cwd);
        app->current_cwd = g_strdup(cwd);
    }
    free_pi_argv(app->pi_argv);
    app->pi_argv = build_pi_argv(app,
        session_file && *session_file ? session_file : NULL);
    clear_attachments(app);
    app->assistant_live = FALSE;
    if (!(session_file && *session_file))
        show_notice(app, tr("正在重启 PI 进程…"), FALSE);
    if (app->restart_button)
        gtk_widget_set_sensitive(GTK_WIDGET(app->restart_button), FALSE);
    start_pi_client(app);
    ada_perf_log("switch.restart_started", perf_t0);
    schedule_refresh(app);
}

static void rollback_switch_view(App *app, guint generation)
{
    if (!app || app->sh->exiting || generation != app->session_generation)
        return;
    app->switch_syncing = FALSE;
    g_clear_pointer(&app->sh->pending_fork_delete_path, g_free);
    char *prev = app->switch_prev_path;
    char *prev_cwd = app->switch_prev_cwd;
    app->switch_prev_path = NULL;
    app->switch_prev_cwd = NULL;
    if (prev_cwd) {
        g_free(app->current_cwd);
        app->current_cwd = prev_cwd;
    } else {
        g_clear_pointer(&app->current_cwd, g_free);
    }
    g_free(app->view_session_path);
    app->view_session_path = prev;
    if (app->view_session_path && *app->view_session_path) {
        app->session_generation++;
        history_show_tail(app, app->view_session_path, app->session_generation);
    } else {
        chat_clear(app);
    }
    update_session_current_row(app);
    set_session_active(app, app->view_session_path && *app->view_session_path);
    if (app->notice_timeout_id) {
        g_source_remove(app->notice_timeout_id);
        app->notice_timeout_id = 0;
    }
    if (app->notice_label) {
        gtk_label_set_text(app->notice_label, "");
        gtk_widget_set_visible(GTK_WIDGET(app->notice_label), FALSE);
    }
    schedule_refresh(app);
}

typedef struct {
    AsyncCtx async;
    char *old_path;
    gboolean delete_old;
} ForkChooseCtx;

static void fork_choose_ctx_free(gpointer data)
{
    ForkChooseCtx *ctx = data;
    g_free(ctx->old_path);
    g_free(ctx);
}

static void on_fork_dir_chosen(GObject *source, GAsyncResult *res,
                               gpointer user_data)
{
    ForkChooseCtx *ctx = user_data;
    App *app = async_ctx_detach(&ctx->async);
    GError *err = NULL;
    GFile *folder = gtk_file_dialog_select_folder_finish(
        GTK_FILE_DIALOG(source), res, &err);
    if (!folder) {
        if (app && !dialog_was_cancelled(err))
            show_error_line(app, tr("在其它目录继续"),
                            err ? err->message : tr("无法打开目录选择器"));
        g_clear_error(&err);
        fork_choose_ctx_free(ctx);
        return;
    }
    char *path = g_file_get_path(folder);
    g_object_unref(folder);
    if (app && path && *path)
        fork_session_to_dir(app, ctx->old_path, path, ctx->delete_old,
                            tr("在其它目录继续"));
    g_free(path);
    fork_choose_ctx_free(ctx);
}

static void fork_choose_dir(App *app, const char *old_path, gboolean delete_old)
{
    if (!app || !old_path || !*old_path)
        return;
    App *src = tab_find_by_session_path(app, old_path);
    if (src && src->state &&
        pi_session_state_status(src->state) == PI_AGENT_RUNNING) {
        show_error_line(app, tr("在其它目录继续"),
                        tr("当前会话正在运行，请先停止"));
        return;
    }
    ForkChooseCtx *ctx = g_new0(ForkChooseCtx, 1);
    async_ctx_init(app, &ctx->async);
    ctx->old_path = g_strdup(old_path);
    ctx->delete_old = delete_old;
    GtkFileDialog *dlg = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dlg, tr("选择继续会话的工作目录"));
    gtk_file_dialog_select_folder(dlg, app->sh->window, NULL,
                                  on_fork_dir_chosen, ctx);
    g_object_unref(dlg);
}

static gboolean session_file_is_forkable(const char *path)
{
    if (!path || !*path)
        return FALSE;
    GStatBuf st;
    return g_stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0;
}

static void fork_session_to_dir(App *app, const char *old_path,
                                const char *target_cwd, gboolean delete_old,
                                const char *action_label)
{
    const char *label = (action_label && *action_label)
        ? action_label : tr("在其它目录继续");
    if (!app || app->sh->exiting || !old_path || !*old_path ||
        !target_cwd || !*target_cwd)
        return;
    if (!g_file_test(target_cwd, G_FILE_TEST_IS_DIR)) {
        show_error_line(app, label, tr("所选工作目录不存在"));
        return;
    }
    if (!session_file_is_forkable(old_path)) {
        show_error_line(app, label, tr("会话文件不存在或为空"));
        return;
    }
    Shared *sh = app->sh;
    char *fork_source = g_strdup(old_path);
    App *tab = tab_create(app);
    if (!tab) {
        g_free(fork_source);
        return;
    }
    g_free(sh->pending_fork_delete_path);
    sh->pending_fork_delete_path = delete_old ? g_strdup(fork_source) : NULL;

    tab->session_generation++;
    guint generation = tab->session_generation;
    g_free(tab->view_session_path);
    tab->view_session_path = g_strdup(fork_source);
    tab->assistant_live = FALSE;
    tab->switch_syncing = TRUE;
    clear_attachments(tab);
    set_session_active(tab, TRUE);
    history_show_tail(tab, fork_source, generation);
    show_notice(tab, tr("正在目标目录创建派生会话…"), FALSE);
    tab_activate(tab);
    update_session_current_row(tab);

    g_free(tab->current_cwd);
    tab->current_cwd = g_strdup(target_cwd);
    free_pi_argv(tab->pi_argv);
    tab->pi_argv = build_pi_fork_argv(tab, fork_source);
    g_free(fork_source);
    tab->assistant_live = FALSE;
    if (tab->restart_button)
        gtk_widget_set_sensitive(GTK_WIDGET(tab->restart_button), FALSE);
    update_cwd_button(tab);
    if (!start_pi_client(tab)) {
        g_clear_pointer(&sh->pending_fork_delete_path, g_free);
        show_error_line(tab, label, tr("启动 PI 进程失败"));
    }
    schedule_refresh(tab);
}

/* ---- Empty state (no active conversation) ---- */

static void update_conversation_visibility(App *app)
{
    if (!app)
        return;
    gboolean active = app->session_active;
    if (app->main_toolbar)
        gtk_widget_set_visible(app->main_toolbar, active);
    if (app->conversation_box)
        gtk_widget_set_visible(app->conversation_box, active);
    if (app->sh && app->sh->shell)
        update_empty_state(app->sh->shell);
}

static void set_session_active(App *app, gboolean active)
{
    if (!app)
        return;
    app->session_active = active;
    update_conversation_visibility(app);
    schedule_refresh(app);
}

/* ---- Working directory display & switching ---- */

static void update_cwd_button(App *app)
{
    if (!app || !app->cwd_button || !app->cwd_button_label)
        return;
    const char *cwd = app->current_cwd;
    gboolean has_cwd = cwd && *cwd;
    char *display = NULL;
    if (has_cwd) {
        const char *home = g_get_home_dir();
        if (home && *home) {
            gsize n = strlen(home);
            if (strncmp(cwd, home, n) == 0 &&
                (cwd[n] == '\0' || cwd[n] == '/')) {
                display = cwd[n] == '\0'
                    ? g_strdup("~")
                    : g_strdup_printf("~%s", cwd + n);
            }
        }
    }
    if (!display)
        display = g_strdup(has_cwd ? cwd : tr("（未知）"));
    set_label_text_if_changed(app->cwd_button_label, display);
    g_free(display);
    if (has_cwd) {
        char *tip = g_strdup_printf(tr("当前工作目录：%s（点击切换）"), cwd);
        gtk_widget_set_tooltip_text(app->cwd_button, tip);
        g_free(tip);
    } else {
        gtk_widget_set_tooltip_text(app->cwd_button, tr("切换工作目录"));
    }
    gboolean running = app->state &&
        pi_session_state_status(app->state) == PI_AGENT_RUNNING;
    gtk_widget_set_sensitive(app->cwd_button,
                             !app->sh->exiting && !running && !app->switch_syncing);
}

static void cwd_apply_target(App *app, const char *target_cwd)
{
    if (!app || app->sh->exiting || !target_cwd || !*target_cwd)
        return;
    if (app->state && pi_session_state_status(app->state) == PI_AGENT_RUNNING) {
        show_error_line(app, tr("切换工作目录"),
                        tr("当前会话正在运行，请先停止"));
        return;
    }
    if (!g_file_test(target_cwd, G_FILE_TEST_IS_DIR)) {
        show_error_line(app, tr("切换工作目录"), tr("所选工作目录不存在"));
        return;
    }
    if (g_strcmp0(app->current_cwd, target_cwd) == 0) {
        show_notice(app, tr("当前已在该工作目录"), FALSE);
        return;
    }
    const char *sf = app->state
        ? pi_session_state_session_file(app->state) : NULL;
    if (!sf || !*sf)
        sf = app->view_session_path;
    if (!session_file_is_forkable(sf)) {
        /* Fresh/draft session whose JSONL has not been written yet (pi
         * reports a planned sessionFile path): just restart PI in the new
         * directory; there is no persisted history to fork. */
        g_string_truncate(app->session_file, 0);
        g_clear_pointer(&app->view_session_path, g_free);
        restart_pi_process(app, NULL, target_cwd);
        g_string_truncate(app->session_file, 0);
        return;
    }
    fork_session_to_dir(app, sf, target_cwd, FALSE, tr("切换工作目录"));
}

static void on_cwd_folder_chosen(GObject *source, GAsyncResult *res,
                                 gpointer user_data)
{
    AsyncCtx *actx = user_data;
    App *app = async_ctx_detach(actx);
    g_free(actx);
    GError *err = NULL;
    GFile *folder = gtk_file_dialog_select_folder_finish(
        GTK_FILE_DIALOG(source), res, &err);
    if (!folder) {
        if (app && !dialog_was_cancelled(err))
            show_error_line(app, tr("切换工作目录"),
                            err ? err->message : tr("无法打开目录选择器"));
        g_clear_error(&err);
        return;
    }
    char *path = g_file_get_path(folder);
    g_object_unref(folder);
    if (app && path && *path)
        cwd_apply_target(app, path);
    g_free(path);
}

static void cwd_choose_folder(App *app)
{
    if (!app || app->sh->exiting)
        return;
    if (app->state && pi_session_state_status(app->state) == PI_AGENT_RUNNING) {
        show_error_line(app, tr("切换工作目录"),
                        tr("当前会话正在运行，请先停止"));
        return;
    }
    GtkFileDialog *dlg = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dlg, tr("选择新的工作目录"));
    if (app->current_cwd && *app->current_cwd &&
        g_file_test(app->current_cwd, G_FILE_TEST_IS_DIR)) {
        GFile *initial = g_file_new_for_path(app->current_cwd);
        gtk_file_dialog_set_initial_folder(dlg, initial);
        g_object_unref(initial);
    }
    gtk_file_dialog_select_folder(dlg, app->sh->window, NULL,
                                  on_cwd_folder_chosen, async_ctx_new(app));
    g_object_unref(dlg);
}

static void cwd_popover_closed(GtkPopover *popover, gpointer user_data)
{
    (void)user_data;
    GtkWidget *w = GTK_WIDGET(popover);
    if (gtk_widget_get_parent(w))
        gtk_widget_unparent(w);
}

static void on_cwd_menu_switch(GtkButton *button, gpointer user_data)
{
    (void)button;
    GtkWidget *pop = GTK_WIDGET(user_data);
    App *app = g_object_get_data(G_OBJECT(pop), "ada-app");
    gtk_popover_popdown(GTK_POPOVER(pop));
    if (app)
        cwd_choose_folder(app);
}

static void on_cwd_menu_open_dir(GtkButton *button, gpointer user_data)
{
    (void)button;
    GtkWidget *pop = GTK_WIDGET(user_data);
    App *app = g_object_get_data(G_OBJECT(pop), "ada-app");
    char *cwd = app && app->current_cwd ? g_strdup(app->current_cwd) : NULL;
    gtk_popover_popdown(GTK_POPOVER(pop));
    if (app && cwd && *cwd)
        launch_directory_in_file_manager(app, cwd, tr("打开所在目录"));
    g_free(cwd);
}

static void on_cwd_menu_copy_path(GtkButton *button, gpointer user_data)
{
    (void)button;
    GtkWidget *pop = GTK_WIDGET(user_data);
    App *app = g_object_get_data(G_OBJECT(pop), "ada-app");
    char *cwd = app && app->current_cwd ? g_strdup(app->current_cwd) : NULL;
    gtk_popover_popdown(GTK_POPOVER(pop));
    if (app && cwd && *cwd) {
        GdkClipboard *cb = gtk_widget_get_clipboard(GTK_WIDGET(app->sh->window));
        gdk_clipboard_set_text(cb, cwd);
        show_notice(app, tr("已复制工作目录"), FALSE);
    }
    g_free(cwd);
}

static void on_cwd_button_clicked(GtkButton *button, gpointer user_data)
{
    App *app = user_data;
    if (!app || app->sh->exiting || app->switch_syncing)
        return;
    if (app->state && pi_session_state_status(app->state) == PI_AGENT_RUNNING) {
        show_error_line(app, tr("切换工作目录"),
                        tr("当前会话正在运行，请先停止"));
        return;
    }
    GtkWidget *pop = gtk_popover_new();
    gtk_popover_set_has_arrow(GTK_POPOVER(pop), TRUE);
    g_object_set_data(G_OBJECT(pop), "ada-app", app);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_margin_top(box, 6);
    gtk_widget_set_margin_bottom(box, 6);
    gtk_widget_set_margin_start(box, 6);
    gtk_widget_set_margin_end(box, 6);
    const char *cwd = (app->current_cwd && *app->current_cwd)
        ? app->current_cwd : tr("（未知）");
    GtkWidget *path_lbl = gtk_label_new(cwd);
    gtk_label_set_xalign(GTK_LABEL(path_lbl), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(path_lbl), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_max_width_chars(GTK_LABEL(path_lbl), 40);
    gtk_widget_add_css_class(path_lbl, "dim-label");
    gtk_widget_add_css_class(path_lbl, "ada-session-meta");
    gtk_widget_set_margin_bottom(path_lbl, 4);
    gtk_box_append(GTK_BOX(box), path_lbl);
    GtkWidget *switch_btn = gtk_button_new_with_label(tr("切换工作目录…"));
    gtk_button_set_has_frame(GTK_BUTTON(switch_btn), FALSE);
    GtkWidget *open_btn = gtk_button_new_with_label(tr("打开所在目录"));
    gtk_button_set_has_frame(GTK_BUTTON(open_btn), FALSE);
    GtkWidget *copy_btn = gtk_button_new_with_label(tr("复制路径"));
    gtk_button_set_has_frame(GTK_BUTTON(copy_btn), FALSE);
    g_signal_connect(switch_btn, "clicked",
                     G_CALLBACK(on_cwd_menu_switch), pop);
    g_signal_connect(open_btn, "clicked",
                     G_CALLBACK(on_cwd_menu_open_dir), pop);
    g_signal_connect(copy_btn, "clicked",
                     G_CALLBACK(on_cwd_menu_copy_path), pop);
    gtk_box_append(GTK_BOX(box), switch_btn);
    GtkWidget *sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_box_append(GTK_BOX(box), sep);
    gtk_box_append(GTK_BOX(box), open_btn);
    gtk_box_append(GTK_BOX(box), copy_btn);
    gtk_popover_set_child(GTK_POPOVER(pop), box);
    g_signal_connect(pop, "closed", G_CALLBACK(cwd_popover_closed), NULL);
    gtk_widget_set_parent(pop, GTK_WIDGET(button));
    gtk_popover_popup(GTK_POPOVER(pop));
}

static void switch_to_session(App *app, const AdaSessionInfo *info)
{
    if (!app || !info || !info->path || app->sh->exiting)
        return;
    if (session_cwd_is_missing(info)) {
        show_missing_cwd_dialog(app, info);
        return;
    }
    App *existing = tab_find_by_session_path(app, info->path);
    if (existing) {
        tab_activate(existing);
        return;
    }
    open_session_in_tab(app, info);
}

static gboolean start_pi_client(App *app)
{
    if (app->ext_ui)
        extension_ui_cancel_all(app->ext_ui);
    char *prepend_dir = NULL;
    if (app->sh->resolved_pi_path && strchr(app->sh->resolved_pi_path, '/'))
        prepend_dir = g_path_get_dirname(app->sh->resolved_pi_path);
    char **envp = build_env_with_path(prepend_dir);

    PiClientOptions opts;
    memset(&opts, 0, sizeof(opts));
    opts.argv = app->pi_argv;
    opts.envp = envp;
    opts.cwd = (app->current_cwd && *app->current_cwd)
        ? app->current_cwd
        : ((app->sh->config.cwd && *app->sh->config.cwd) ? app->sh->config.cwd : NULL);
    PiClientCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.on_event = on_client_event;
    cbs.on_exit = on_client_exit;
    app->client = pi_client_new(&opts, &cbs, app);
    app->state = pi_client_state(app->client);
    if (g_getenv("ADA_DEBUG"))
        g_printerr("ADA_DEBUG: launching %s (cwd=%s)\n",
                   app->sh->resolved_pi_path ? app->sh->resolved_pi_path : "?",
                   opts.cwd ? opts.cwd : "(inherit)");
    GError *err = NULL;
    gboolean started = pi_client_start(app->client, &err);
    if (g_getenv("ADA_DEBUG") && !started)
        g_printerr("ADA_DEBUG: start failed: %s\n", err ? err->message : "?");
    free_env_array(envp);
    g_free(prepend_dir);
    if (!started) {
        char *msg = g_strdup_printf(tr("[启动 PI 失败] %s\n"),
                                    err ? err->message : tr("未知错误"));
        append_transcript(app, msg);
        g_free(msg);
        append_transcript(app,
            T("请确认已安装 pi 并加入 PATH；也可在 ~/.config/paipai-ai-assistant/config.ini "
              "中设置 pi_command=<绝对路径>，或设置环境变量 PI_BIN。\n",
              "Please ensure pi is installed and in PATH; alternatively edit "
              "~/.config/paipai-ai-assistant/config.ini and set pi_command=<absolute path>, "
              "or set the PI_BIN environment variable.\n"));
        g_clear_error(&err);
        pi_client_free(app->client);
        app->client = NULL;
        app->state = NULL;
        return FALSE;
    }
    app->assistant_live = FALSE;
    app->process_exited = FALSE;
    pi_client_request(app->client, "get_state", NULL, 10000, on_state_resp, app, NULL);
    pi_client_request(app->client, "get_available_models", NULL, 10000,
                      on_models_resp, app, NULL);
    request_thinking_levels(app);
    request_commands(app);
    request_session_stats(app);
    return TRUE;
}

static void on_restart_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    if (app->sh->exiting || (app->client && pi_client_is_running(app->client)))
        return;
    if (app->client && app->state && pi_session_state_session_file(app->state))
        g_string_assign(app->session_file, pi_session_state_session_file(app->state));
    if (app->ext_ui)
        extension_ui_cancel_all(app->ext_ui);
    if (app->client) {
        pi_client_free(app->client);
        app->client = NULL;
        app->state = NULL;
    }
    free_pi_argv(app->pi_argv);
    app->pi_argv = build_pi_argv(
        app, app->session_file->len ? app->session_file->str : NULL);
    show_notice(app, tr("正在重启 PI 进程…"), FALSE);
    if (app->restart_button)
        gtk_widget_set_sensitive(GTK_WIDGET(app->restart_button), FALSE);
    start_pi_client(app);
    schedule_refresh(app);
}

static void on_window_destroy(GtkWidget *widget, gpointer user_data)
{
    App *shell = user_data;
    if (!shell || !shell->sh)
        return;
    Shared *sh = shell->sh;
    sh->exiting = TRUE;
    int w = gtk_widget_get_width(widget);
    int h = gtk_widget_get_height(widget);
    if (w > 0 && h > 0) {
        sh->config.window_width = w;
        sh->config.window_height = h;
    }
    sh->config.font_size = sh->font_size;
    App *active = sh->active_tab;
    if (active && active->state) {
        const char *mid = pi_session_state_model_id(active->state);
        const char *prov = pi_session_state_provider(active->state);
        const char *tl = pi_session_state_thinking_level(active->state);
        const char *sf = pi_session_state_session_file(active->state);
        if (mid) {
            g_free(sh->config.model_id);
            sh->config.model_id = g_strdup(mid);
        }
        if (prov) {
            g_free(sh->config.model_provider);
            sh->config.model_provider = g_strdup(prov);
        }
        if (tl) {
            g_free(sh->config.thinking_level);
            sh->config.thinking_level = g_strdup(tl);
        }
        if (sf) {
            g_free(sh->config.last_session_file);
            sh->config.last_session_file = g_strdup(sf);
        }
    }
    ada_config_save(&sh->config);
    if (sh->session_search_timeout) {
        g_source_remove(sh->session_search_timeout);
        sh->session_search_timeout = 0;
    }
    for (GSList *l = sh->scan_jobs; l; l = l->next) {
        SessionScanJob *job = l->data;
        job->app = NULL;
    }
    g_slist_free(sh->scan_jobs);
    sh->scan_jobs = NULL;
    for (GSList *l = sh->async_ctxs; l; l = l->next) {
        AsyncCtx *ctx = l->data;
        if (ctx) {
            ctx->app = NULL;
            ctx->link = NULL;
        }
    }
    g_slist_free(sh->async_ctxs);
    sh->async_ctxs = NULL;
    if (sh->tabs) {
        for (guint i = 0; i < sh->tabs->len; i++) {
            App *tab = g_ptr_array_index(sh->tabs, i);
            tab_cleanup(tab);
        }
    }
    if (sh->notebook) {
        GtkNotebook *nb = GTK_NOTEBOOK(sh->notebook);
        gtk_notebook_set_current_page(nb, -1);
        while (gtk_notebook_get_n_pages(nb) > 0)
            gtk_notebook_remove_page(nb, 0);
        sh->notebook = NULL;
    }
    sh->active_tab = NULL;
    if (sh->tabs) {
        for (guint i = 0; i < sh->tabs->len; i++)
            g_free(g_ptr_array_index(sh->tabs, i));
        g_ptr_array_free(sh->tabs, TRUE);
        sh->tabs = NULL;
    }
    if (sh->child_windows) {
        while (sh->child_windows->len > 0) {
            guint last = sh->child_windows->len - 1;
            GtkWindow *cw = GTK_WINDOW(g_ptr_array_index(sh->child_windows,
                                                          last));
            g_ptr_array_remove_index(sh->child_windows, last);
            if (cw)
                gtk_window_destroy(cw);
        }
        g_ptr_array_free(sh->child_windows, TRUE);
        sh->child_windows = NULL;
    }
    if (sh->clip_watch) {
        struct ClipboardWatch *cw = sh->clip_watch;
        sh->clip_watch = NULL;
        cw->app = NULL;
        cw->destroyed = TRUE;
        if (cw->clipboard && cw->changed_handler_id)
            g_signal_handler_disconnect(cw->clipboard, cw->changed_handler_id);
        cw->changed_handler_id = 0;
        if (cw->cancel)
            g_cancellable_cancel(cw->cancel);
        clip_watch_maybe_free(cw);
    }
    if (sh->clipboard_history)
        g_ptr_array_free(sh->clipboard_history, TRUE);
    if (sh->plugin_job) {
        ada_pi_cli_cancel(sh->plugin_job);
        sh->plugin_job = NULL;
    }
    if (sh->session_list) {
        gtk_list_box_remove_all(sh->session_list);
        sh->session_list = NULL;
    }
    if (sh->sessions)
        g_ptr_array_free(sh->sessions, TRUE);
    g_free(sh->pending_fork_delete_path);
    g_free(sh->pending_rename_path);
    g_free(sh->pending_rename_name);
    tab_cleanup(shell);
    if (sh->css_provider) {
        gtk_style_context_remove_provider_for_display(
            gdk_display_get_default(), GTK_STYLE_PROVIDER(sh->css_provider));
        g_object_unref(sh->css_provider);
        sh->css_provider = NULL;
    }
    g_free(sh->resolved_pi_path);
    ada_config_clear(&sh->config);
    g_free(shell);
    g_free(sh);
}

static gboolean window_close_request(GtkWindow *window, gpointer user_data)
{
    (void)window;
    App *shell = user_data;
    Shared *sh = shell ? shell->sh : NULL;
    if (sh && sh->tabs) {
        for (guint i = 0; i < sh->tabs->len; i++) {
            App *tab = g_ptr_array_index(sh->tabs, i);
            if (tab && tab->client)
                pi_client_shutdown(tab->client, 200);
        }
    }
    return FALSE; /* allow default destroy */
}

static void on_new_dir_chosen(GObject *source, GAsyncResult *res,
                              gpointer user_data)
{
    AsyncCtx *actx = user_data;
    App *app = async_ctx_detach(actx);
    g_free(actx);
    GError *err = NULL;
    GFile *folder = gtk_file_dialog_select_folder_finish(
        GTK_FILE_DIALOG(source), res, &err);
    if (!folder) {
        if (app && !dialog_was_cancelled(err))
            show_error_line(app, tr("新建会话"), err ? err->message : tr("无法打开目录选择器"));
        g_clear_error(&err);
        return;
    }
    char *path = g_file_get_path(folder);
    g_object_unref(folder);
    if (app && path && *path) {
        App *tab = tab_create(app);
        if (tab) {
            tab->session_generation++;
            tab->assistant_live = FALSE;
            tab->switch_syncing = FALSE;
            set_session_active(tab, TRUE);
            tab_activate(tab);
            restart_pi_process(tab, NULL, path);
        }
    }
    g_free(path);
}

/* ---- Plugin / extension manager (PI CLI subprocess) ---- */

typedef struct {
    App *app;
    gboolean mutate;
    char *action;
    char *command_line;
} PluginCliCtx;

static void open_plugin_dialog(App *app);
static void plugin_refresh_list(App *app);
static void plugin_parse_list(App *app, const char *out);
static void plugin_append_output(App *app, const char *text);

static void plugin_cli_done(gboolean success, int exit_status,
                            const char *stdout_text, const char *stderr_text,
                            const char *spawn_error, gpointer user_data)
{
    PluginCliCtx *ctx = user_data;
    App *app = ctx->app;
    app->sh->plugin_busy = FALSE;
    app->sh->plugin_job = NULL;
    if (app->sh->plugin_output) {
        GString *msg = g_string_new(NULL);
        g_string_append_printf(msg, "$ %s\n", ctx->command_line ?
                               ctx->command_line : "");
        if (spawn_error && *spawn_error)
            g_string_append_printf(msg, tr("启动失败: %s\n"), spawn_error);
        if (stdout_text && *stdout_text)
            g_string_append(msg, stdout_text);
        if (stderr_text && *stderr_text) {
            if (msg->len && msg->str[msg->len - 1] != '\n')
                g_string_append_c(msg, '\n');
            g_string_append_printf(msg, "[stderr]\n%s", stderr_text);
        }
        if (!success && !(spawn_error && *spawn_error)) {
            if (msg->len && msg->str[msg->len - 1] != '\n')
                g_string_append_c(msg, '\n');
            g_string_append_printf(msg, tr("[退出码 %d]\n"), exit_status);
        }
        plugin_append_output(app, msg->str);
        g_string_free(msg, TRUE);
    }
    gboolean is_list = g_strcmp0(ctx->action, "list") == 0;
    if (is_list && success && app->sh->plugin_list)
        plugin_parse_list(app, stdout_text);
    if (ctx->mutate && success) {
        if (app->sh->plugin_window)
            plugin_refresh_list(app);
        App *active = app->sh->active_tab;
        gboolean busy = FALSE;
        if (app->sh->tabs) {
            for (guint i = 0; i < app->sh->tabs->len; i++) {
                App *tab = g_ptr_array_index(app->sh->tabs, i);
                if (!tab || !tab->client || !pi_client_is_running(tab->client))
                    continue;
                if (tab->state &&
                    pi_session_state_status(tab->state) == PI_AGENT_RUNNING) {
                    busy = TRUE;
                    continue;
                }
                const char *sf = tab->state
                    ? pi_session_state_session_file(tab->state) : NULL;
                char *copy = g_strdup(sf && *sf ? sf : NULL);
                char *cwd = g_strdup(tab->current_cwd);
                if (active == tab)
                    show_notice(tab, tr("插件配置已更新，正在重启 PI 以加载…"), FALSE);
                restart_pi_process(tab, copy, cwd);
                g_free(copy);
                g_free(cwd);
            }
        }
        if (busy && active)
            show_notice(active, tr("插件配置已更新，请在空闲时重启 PI 以加载"), FALSE);
    }
    g_free(ctx->action);
    g_free(ctx->command_line);
    g_free(ctx);
}

static void plugin_exec(App *app, gboolean mutate, const char *action, ...)
{
    if (!app)
        return;
    if (app->sh->plugin_busy) {
        plugin_append_output(app, tr("已有插件命令正在执行，请稍候...\n"));
        return;
    }
    char *pi_path = (app->sh->resolved_pi_path && *app->sh->resolved_pi_path)
        ? g_strdup(app->sh->resolved_pi_path)
        : resolve_pi_command(app->sh->config.pi_command);
    GPtrArray *args = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(args, g_strdup(pi_path));
    va_list ap;
    va_start(ap, action);
    const char *arg;
    while ((arg = va_arg(ap, const char *)) != NULL)
        g_ptr_array_add(args, g_strdup(arg));
    va_end(ap);
    g_ptr_array_add(args, NULL);
    GString *cmd = g_string_new(NULL);
    for (guint i = 0; i < args->len - 1; i++) {
        if (i)
            g_string_append_c(cmd, ' ');
        g_string_append(cmd, (const char *)g_ptr_array_index(args, i));
    }
    app->sh->plugin_busy = TRUE;
    plugin_append_output(app, cmd->str);
    plugin_append_output(app, "\n");
    PluginCliCtx *ctx = g_new0(PluginCliCtx, 1);
    ctx->app = app;
    ctx->mutate = mutate;
    ctx->action = g_strdup(action);
    ctx->command_line = g_string_free(cmd, FALSE);
    const char *cli_cwd = (app->current_cwd && *app->current_cwd)
        ? app->current_cwd
        : ((app->sh->active_tab && app->sh->active_tab->current_cwd &&
            *app->sh->active_tab->current_cwd)
           ? app->sh->active_tab->current_cwd : NULL);
    app->sh->plugin_job = ada_pi_cli_run(
        cli_cwd, (const char *const *)args->pdata, plugin_cli_done, ctx);
    g_ptr_array_free(args, TRUE);
    g_free(pi_path);
}

static void plugin_append_output(App *app, const char *text)
{
    if (!app->sh->plugin_output || !text)
        return;
    GtkTextBuffer *buf = gtk_text_view_get_buffer(app->sh->plugin_output);
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(buf, &end);
    gtk_text_buffer_insert(buf, &end, text, -1);
    gtk_text_buffer_get_end_iter(buf, &end);
    gtk_text_view_scroll_to_iter(app->sh->plugin_output, &end, 0.0, FALSE, 0, 0);
}

static char *trim_copy(const char *s)
{
    char *c = g_strdup(s ? s : "");
    g_strstrip(c);
    return c;
}

static void on_plugin_remove_clicked(GtkButton *button, gpointer user_data);

static GtkWidget *make_plugin_row(App *app, const char *source, const char *path,
                                  const char *scope)
{
    GtkWidget *row = gtk_list_box_row_new();
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_top(outer, 5);
    gtk_widget_set_margin_bottom(outer, 5);
    gtk_widget_set_margin_start(outer, 8);
    gtk_widget_set_margin_end(outer, 6);
    GtkWidget *text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
    gtk_widget_set_hexpand(text, TRUE);
    GtkWidget *src_lbl = gtk_label_new(source);
    gtk_label_set_xalign(GTK_LABEL(src_lbl), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(src_lbl), PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(src_lbl, "ada-session-title");
    gtk_box_append(GTK_BOX(text), src_lbl);
    char *sub = g_strdup_printf("%s%s%s",
        g_strcmp0(scope, "project") == 0 ? tr("项目") : tr("用户"),
        path && *path ? " · " : "", path ? path : "");
    GtkWidget *sub_lbl = gtk_label_new(sub);
    g_free(sub);
    gtk_label_set_xalign(GTK_LABEL(sub_lbl), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(sub_lbl), PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_add_css_class(sub_lbl, "dim-label");
    gtk_widget_add_css_class(sub_lbl, "ada-session-meta");
    gtk_box_append(GTK_BOX(text), sub_lbl);
    gtk_box_append(GTK_BOX(outer), text);
    GtkWidget *rm = ada_icon_button_new("delete", tr("卸载此插件/包"));
    g_object_set_data_full(G_OBJECT(rm), "ada-plugin-source",
                           g_strdup(source), g_free);
    g_object_set_data_full(G_OBJECT(rm), "ada-plugin-scope",
                           g_strdup(scope ? scope : "user"), g_free);
    g_object_set_data(G_OBJECT(rm), "ada-app", app);
    g_signal_connect(rm, "clicked", G_CALLBACK(on_plugin_remove_clicked), NULL);
    gtk_box_append(GTK_BOX(outer), rm);
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), outer);
    return row;
}

static void plugin_parse_list(App *app, const char *out)
{
    if (!app->sh->plugin_list || !out)
        return;
    gtk_list_box_remove_all(app->sh->plugin_list);
    char **lines = g_strsplit(out, "\n", -1);
    char *scope = g_strdup("user");
    guint added = 0;
    for (guint i = 0; lines[i]; i++) {
        const char *line = lines[i];
        if (strstr(line, "Project packages"))
            g_strlcpy(scope, "project", 8);
        else if (strstr(line, "User packages"))
            g_strlcpy(scope, "user", 5);
        gsize lead = 0;
        while (line[lead] == ' ')
            lead++;
        if (lead == 2 && line[lead] && line[lead] != ' ' &&
            !g_str_has_suffix(line, ":")) {
            char *source = trim_copy(line);
            if (!*source) {
                g_free(source);
                continue;
            }
            char *path = NULL;
            if (lines[i + 1]) {
                const char *next = lines[i + 1];
                gsize nlead = 0;
                while (next[nlead] == ' ')
                    nlead++;
                if (nlead >= 4 && next[nlead]) {
                    path = trim_copy(next);
                    i++;
                }
            }
            GtkWidget *row = make_plugin_row(app, source, path, scope);
            gtk_list_box_append(app->sh->plugin_list, row);
            added++;
            g_free(path);
            g_free(source);
        }
    }
    if (added == 0) {
        GtkWidget *row = gtk_list_box_row_new();
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
        GtkWidget *lbl = gtk_label_new(tr("未发现已安装的插件/扩展包"));
        gtk_widget_add_css_class(lbl, "dim-label");
        gtk_widget_set_margin_top(lbl, 10);
        gtk_widget_set_margin_bottom(lbl, 10);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), lbl);
        gtk_list_box_append(app->sh->plugin_list, row);
    }
    g_free(scope);
    g_strfreev(lines);
}

static void plugin_refresh_list(App *app)
{
    if (!app)
        return;
    if (app->sh->plugin_busy)
        return;
    plugin_exec(app, FALSE, "list", "list", NULL);
}

typedef struct {
    App *app;
    char *source;
    char *scope;
    gboolean install;
    GtkWindow *window;
} PluginConfirmCtx;

static void plugin_confirm_ctx_free(gpointer data)
{
    PluginConfirmCtx *ctx = data;
    g_free(ctx->source);
    g_free(ctx->scope);
    g_free(ctx);
}

static void plugin_exec_confirm(App *app, gboolean install,
                                const char *source, const char *scope)
{
    gboolean local = g_strcmp0(scope, "project") == 0;
    if (install) {
        if (local)
            plugin_exec(app, TRUE, "install", "install", source, "-l", NULL);
        else
            plugin_exec(app, TRUE, "install", "install", source, NULL);
    } else {
        if (local)
            plugin_exec(app, TRUE, "remove", "remove", source, "-l", NULL);
        else
            plugin_exec(app, TRUE, "remove", "remove", source, NULL);
    }
}

static void on_plugin_confirm_ok(GtkButton *button, gpointer user_data)
{
    (void)button;
    PluginConfirmCtx *ctx = user_data;
    App *app = ctx->app;
    gboolean install = ctx->install;
    char *source = g_strdup(ctx->source);
    char *scope = g_strdup(ctx->scope);
    gtk_window_destroy(ctx->window);
    plugin_exec_confirm(app, install, source, scope);
    g_free(source);
    g_free(scope);
}

static void on_plugin_confirm_cancel(GtkButton *button, gpointer user_data)
{
    (void)button;
    PluginConfirmCtx *ctx = user_data;
    gtk_window_destroy(ctx->window);
}

static void open_plugin_confirm(App *app, gboolean install,
                                const char *source, const char *scope)
{
    GtkWidget *win = gtk_window_new();
    gtk_window_set_transient_for(GTK_WINDOW(win), app->sh->plugin_window ?
                                 app->sh->plugin_window : app->sh->window);
    gtk_window_set_modal(GTK_WINDOW(win), TRUE);
    gtk_window_set_title(GTK_WINDOW(win), install ? tr("安装插件") : tr("卸载插件"));
    gtk_window_set_default_size(GTK_WINDOW(win), 460, -1);
    track_child_window(app, GTK_WINDOW(win));
    PluginConfirmCtx *ctx = g_new0(PluginConfirmCtx, 1);
    ctx->app = app;
    ctx->source = g_strdup(source);
    ctx->scope = g_strdup(scope);
    ctx->install = install;
    ctx->window = GTK_WINDOW(win);
    g_object_set_data_full(G_OBJECT(win), "ada-plugin-confirm", ctx,
                           plugin_confirm_ctx_free);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 12);
    gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    char *msg = g_strdup_printf(
        tr("%s\n\n%s\n\n第三方包可能执行扩展代码，请确认来源可信。"),
        install ? tr("确定安装以下插件/包？") : tr("确定卸载以下插件/包？"), source);
    GtkWidget *lbl = gtk_label_new(msg);
    g_free(msg);
    gtk_label_set_wrap(GTK_LABEL(lbl), TRUE);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_box_append(GTK_BOX(box), lbl);
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label(tr("取消"));
    GtkWidget *ok = gtk_button_new_with_label(install ? tr("安装") : tr("卸载"));
    if (!install)
        gtk_widget_add_css_class(ok, "destructive-action");
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_plugin_confirm_cancel), ctx);
    g_signal_connect(ok, "clicked", G_CALLBACK(on_plugin_confirm_ok), ctx);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), ok);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(GTK_WINDOW(win), box);
    gtk_window_present(GTK_WINDOW(win));
}

static void on_plugin_remove_clicked(GtkButton *button, gpointer user_data)
{
    (void)user_data;
    App *app = g_object_get_data(G_OBJECT(button), "ada-app");
    const char *source = g_object_get_data(G_OBJECT(button), "ada-plugin-source");
    const char *scope = g_object_get_data(G_OBJECT(button), "ada-plugin-scope");
    if (!app || !source)
        return;
    open_plugin_confirm(app, FALSE, source, scope ? scope : "user");
}

static void on_plugin_install_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    if (!app->sh->plugin_install_entry)
        return;
    const char *raw = gtk_editable_get_text(GTK_EDITABLE(app->sh->plugin_install_entry));
    char *source = trim_copy(raw);
    if (!*source) {
        g_free(source);
        plugin_append_output(app, tr("请输入 npm: / git: / 本地路径形式的包来源。\n"));
        return;
    }
    gboolean local = app->sh->plugin_local_check &&
        gtk_check_button_get_active(app->sh->plugin_local_check);
    open_plugin_confirm(app, TRUE, source, local ? "project" : "user");
    g_free(source);
}

static void on_plugin_update_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    plugin_exec(app, TRUE, "update", "update", "--extensions", NULL);
}

static void on_plugin_refresh_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    plugin_refresh_list(user_data);
}

static void on_plugin_window_destroy(GtkWidget *widget, gpointer user_data)
{
    (void)widget;
    App *app = user_data;
    app->sh->plugin_window = NULL;
    app->sh->plugin_list = NULL;
    app->sh->plugin_output = NULL;
    app->sh->plugin_install_entry = NULL;
    app->sh->plugin_local_check = NULL;
}

static void open_plugin_dialog(App *app)
{
    if (!app)
        return;
    if (app->sh->plugin_window) {
        gtk_window_present(app->sh->plugin_window);
        return;
    }
    GtkWidget *win = gtk_window_new();
    app->sh->plugin_window = GTK_WINDOW(win);
    gtk_window_set_transient_for(GTK_WINDOW(win), app->sh->window);
    gtk_window_set_title(GTK_WINDOW(win), tr("插件 / 扩展管理"));
    gtk_window_set_default_size(GTK_WINDOW(win), 680, 560);
    track_child_window(app, GTK_WINDOW(win));
    g_signal_connect(win, "destroy", G_CALLBACK(on_plugin_window_destroy), app);
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(root, 10);
    gtk_widget_set_margin_bottom(root, 10);
    gtk_widget_set_margin_start(root, 10);
    gtk_widget_set_margin_end(root, 10);

    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *title = gtk_label_new(tr("已安装的插件 / 扩展包"));
    gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
    gtk_widget_set_hexpand(title, TRUE);
    gtk_widget_add_css_class(title, "ada-session-title");
    gtk_box_append(GTK_BOX(header), title);
    GtkWidget *refresh = ada_icon_button_new("refresh", tr("刷新列表"));
    g_signal_connect(refresh, "clicked", G_CALLBACK(on_plugin_refresh_clicked), app);
    gtk_box_append(GTK_BOX(header), refresh);
    GtkWidget *update = ada_icon_button_new_themed("restart", tr("更新扩展"),
                                                   tr("更新全部已安装扩展 (pi update --extensions)"));
    g_signal_connect(update, "clicked", G_CALLBACK(on_plugin_update_clicked), app);
    gtk_box_append(GTK_BOX(header), update);
    GtkWidget *close = ada_icon_button_new("close", tr("关闭"));
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_destroy), win);
    gtk_box_append(GTK_BOX(header), close);
    gtk_box_append(GTK_BOX(root), header);

    app->sh->plugin_list = GTK_LIST_BOX(gtk_list_box_new());
    gtk_list_box_set_selection_mode(app->sh->plugin_list, GTK_SELECTION_NONE);
    GtkWidget *list_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(list_scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(list_scroll, -1, 170);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(list_scroll),
                                  GTK_WIDGET(app->sh->plugin_list));
    gtk_box_append(GTK_BOX(root), list_scroll);

    GtkWidget *install_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    app->sh->plugin_install_entry = GTK_ENTRY(gtk_entry_new());
    gtk_entry_set_placeholder_text(app->sh->plugin_install_entry,
        tr("npm:@scope/pkg / git:github.com/user/repo / 本地路径"));
    gtk_widget_set_hexpand(GTK_WIDGET(app->sh->plugin_install_entry), TRUE);
    g_signal_connect(app->sh->plugin_install_entry, "activate",
                     G_CALLBACK(on_plugin_install_clicked), app);
    gtk_box_append(GTK_BOX(install_row), GTK_WIDGET(app->sh->plugin_install_entry));
    app->sh->plugin_local_check = GTK_CHECK_BUTTON(
        gtk_check_button_new_with_label(tr("项目 (-l)")));
    gtk_box_append(GTK_BOX(install_row), GTK_WIDGET(app->sh->plugin_local_check));
    GtkWidget *install_btn = gtk_button_new_with_label(tr("安装"));
    gtk_widget_add_css_class(install_btn, "suggested-action");
    g_signal_connect(install_btn, "clicked",
                     G_CALLBACK(on_plugin_install_clicked), app);
    gtk_box_append(GTK_BOX(install_row), install_btn);
    gtk_box_append(GTK_BOX(root), install_row);

    GtkWidget *warn = gtk_label_new(
        tr("注意：第三方插件可执行代码，安装前请确认来源可信；修改后会自动重启空闲的 PI 会话。"));
    gtk_label_set_wrap(GTK_LABEL(warn), TRUE);
    gtk_label_set_xalign(GTK_LABEL(warn), 0.0f);
    gtk_widget_add_css_class(warn, "dim-label");
    gtk_widget_add_css_class(warn, "ada-session-meta");
    gtk_box_append(GTK_BOX(root), warn);

    GtkWidget *out_lbl = gtk_label_new(tr("命令输出："));
    gtk_label_set_xalign(GTK_LABEL(out_lbl), 0.0f);
    gtk_widget_add_css_class(out_lbl, "dim-label");
    gtk_box_append(GTK_BOX(root), out_lbl);
    app->sh->plugin_output = GTK_TEXT_VIEW(gtk_text_view_new());
    gtk_text_view_set_editable(app->sh->plugin_output, FALSE);
    gtk_text_view_set_monospace(app->sh->plugin_output, TRUE);
    gtk_text_view_set_wrap_mode(app->sh->plugin_output, GTK_WRAP_WORD_CHAR);
    GtkWidget *out_scroll = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(out_scroll, TRUE);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(out_scroll),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(out_scroll),
                                  GTK_WIDGET(app->sh->plugin_output));
    gtk_box_append(GTK_BOX(root), out_scroll);

    gtk_window_set_child(GTK_WINDOW(win), root);
    gtk_window_present(GTK_WINDOW(win));
    plugin_refresh_list(app);
}


static void input_append_text(App *app, const char *text)
{
    if (!app || !text || !*text)
        return;
    GtkTextBuffer *b = gtk_text_view_get_buffer(app->input_view);
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(b, &end);
    gtk_text_buffer_insert(b, &end, text, -1);
    gtk_widget_grab_focus(GTK_WIDGET(app->input_view));
}

static void on_upload_file_chosen(GObject *source, GAsyncResult *res,
                                  gpointer user_data)
{
    AsyncCtx *actx = user_data;
    App *app = async_ctx_detach(actx);
    g_free(actx);
    GError *err = NULL;
    GListModel *files = gtk_file_dialog_open_multiple_finish(
        GTK_FILE_DIALOG(source), res, &err);
    if (!files) {
        if (app && !dialog_was_cancelled(err))
            show_error_line(app, tr("上传文件"), err ? err->message : tr("无法打开文件选择器"));
        g_clear_error(&err);
        return;
    }
    if (app) {
        guint n = g_list_model_get_n_items(files);
        for (guint i = 0; i < n; i++) {
            GFile *f = g_list_model_get_item(files, i);
            if (!f)
                continue;
            char *path = g_file_get_path(f);
            if (path) {
                char *ctype = g_content_type_guess(path, NULL, 0, NULL);
                const char *mime = ctype;
                if (g_strcmp0(mime, "image/jpg") == 0)
                    mime = "image/jpeg";
                if (ada_attachment_mime_allowed(mime)) {
                    attachment_add_file(app, path);
                } else {
                    char *ins = strchr(path, ' ')
                        ? g_strdup_printf("@\"%s\" ", path)
                        : g_strdup_printf("@%s ", path);
                    input_append_text(app, ins);
                    g_free(ins);
                }
                g_free(ctype);
            }
            g_free(path);
            g_object_unref(f);
        }
    }
    g_object_unref(files);
}

static void on_upload_file_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    GtkFileDialog *dlg = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dlg, tr("选择要引用的文件"));
    gtk_file_dialog_open_multiple(dlg, app->sh->window, NULL,
                                  on_upload_file_chosen,
                                  async_ctx_new(app));
    g_object_unref(dlg);
}

#define ADA_CLIP_HISTORY_MAX 20
#define ADA_CLIP_ENTRY_MAX_BYTES (200u * 1024u)

static char *clipboard_history_path(void)
{
    return g_build_filename(g_get_user_config_dir(), "paipai-ai-assistant",
                            "clipboard_history.txt", NULL);
}

static void clipboard_history_save(App *app)
{
    if (!app->sh->clipboard_history)
        return;
    char *path = clipboard_history_path();
    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    GString *out = g_string_new(NULL);
    for (guint i = 0; i < app->sh->clipboard_history->len; i++) {
        const char *text = g_ptr_array_index(app->sh->clipboard_history, i);
        char *b64 = g_base64_encode((const guchar *)text, strlen(text));
        g_string_append(out, b64);
        g_string_append_c(out, '\n');
        g_free(b64);
    }
    g_file_set_contents(path, out->str, (gssize)out->len, NULL);
    g_string_free(out, TRUE);
    g_free(path);
}

static void clipboard_history_load(App *app)
{
    char *path = clipboard_history_path();
    char *contents = NULL;
    gsize len = 0;
    if (g_file_get_contents(path, &contents, &len, NULL)) {
        char **lines = g_strsplit(contents, "\n", -1);
        for (guint i = 0; lines[i] && app->sh->clipboard_history->len < ADA_CLIP_HISTORY_MAX; i++) {
            if (!*lines[i])
                continue;
            gsize decoded_len = 0;
            guchar *decoded = g_base64_decode(lines[i], &decoded_len);
            if (decoded && decoded_len > 0 && decoded_len <= ADA_CLIP_ENTRY_MAX_BYTES) {
                char *text = g_strndup((const char *)decoded, decoded_len);
                g_ptr_array_add(app->sh->clipboard_history, text);
            }
            g_free(decoded);
        }
        g_strfreev(lines);
        g_free(contents);
    }
    g_free(path);
}

static void clipboard_history_push(App *app, const char *text)
{
    if (!app || !app->sh->clipboard_history || !text || !*text)
        return;
    gsize len = strlen(text);
    if (len > ADA_CLIP_ENTRY_MAX_BYTES)
        return;
    for (guint i = 0; i < app->sh->clipboard_history->len; i++) {
        if (g_strcmp0(g_ptr_array_index(app->sh->clipboard_history, i), text) == 0) {
            g_ptr_array_remove_index(app->sh->clipboard_history, i);
            break;
        }
    }
    g_ptr_array_insert(app->sh->clipboard_history, 0, g_strdup(text));
    if (app->sh->clipboard_history->len > ADA_CLIP_HISTORY_MAX)
        g_ptr_array_set_size(app->sh->clipboard_history, ADA_CLIP_HISTORY_MAX);
    clipboard_history_save(app);
}

static void on_clipboard_text_ready(GObject *source, GAsyncResult *res,
                                    gpointer user_data)
{
    struct ClipboardWatch *w = user_data;
    char *text = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(source), res, NULL);
    if (!w) {
        g_free(text);
        return;
    }
    if (w->pending_reads > 0)
        w->pending_reads--;
    if (w->app && !w->destroyed && text && *text)
        clipboard_history_push(w->app, text);
    g_free(text);
    clip_watch_maybe_free(w);
}

static void on_clipboard_changed(GdkClipboard *clipboard, gpointer user_data)
{
    struct ClipboardWatch *w = user_data;
    if (!w || !w->app || w->destroyed || !w->cancel)
        return;
    w->pending_reads++;
    gdk_clipboard_read_text_async(clipboard, w->cancel,
                                  on_clipboard_text_ready, w);
}

static char *clipboard_preview(const char *text)
{
    if (!text)
        return g_strdup("");
    const char *nl = strchr(text, '\n');
    gsize line_len = nl ? (gsize)(nl - text) : strlen(text);
    GString *out = g_string_new(NULL);
    for (gsize i = 0; i < line_len && out->len < 100; i++)
        g_string_append_c(out, (text[i] == '\t' || text[i] == '\r') ? ' ' : text[i]);
    if (out->len > 70) {
        gsize cut = 70;
        while (cut > 0 && (((unsigned char)out->str[cut]) & 0xC0) == 0x80)
            cut--;
        g_string_truncate(out, cut);
        g_string_append(out, "…");
    } else if (nl) {
        int lines = 1;
        for (const char *p = nl; *p; p++)
            if (*p == '\n')
                lines++;
        g_string_append_printf(out, tr(" …（%d 行）"), lines);
    }
    return g_string_free(out, FALSE);
}

static void on_paste_popover_closed(GtkPopover *pop, gpointer user_data)
{
    App *app = user_data;
    if (app->paste_popover == GTK_WIDGET(pop))
        app->paste_popover = NULL;
    gtk_widget_unparent(GTK_WIDGET(pop));
}

static void on_paste_history_item(GtkButton *button, gpointer user_data)
{
    App *app = user_data;
    const char *text = g_object_get_data(G_OBJECT(button), "ada-clip-text");
    if (text)
        input_append_text(app, text);
    if (app->paste_popover)
        gtk_popover_popdown(GTK_POPOVER(app->paste_popover));
}

static void on_paste_clear_history(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    if (!app->sh->clipboard_history)
        return;
    g_ptr_array_set_size(app->sh->clipboard_history, 0);
    clipboard_history_save(app);
    if (app->paste_popover)
        gtk_popover_popdown(GTK_POPOVER(app->paste_popover));
    show_notice(app, tr("已清空剪贴板历史"), FALSE);
}

static void show_paste_history_popover(App *app)
{
    if (!app || !app->paste_button)
        return;
    if (app->paste_popover) {
        gtk_popover_popdown(GTK_POPOVER(app->paste_popover));
        return;
    }
    GtkWidget *pop = gtk_popover_new();
    gtk_popover_set_position(GTK_POPOVER(pop), GTK_POS_TOP);
    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_margin_top(outer, 6);
    gtk_widget_set_margin_bottom(outer, 6);
    gtk_widget_set_margin_start(outer, 6);
    gtk_widget_set_margin_end(outer, 6);
    GtkWidget *title = gtk_label_new(tr("剪贴板历史"));
    gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
    gtk_widget_add_css_class(title, "ada-session-title");
    gtk_box_append(GTK_BOX(outer), title);

    GtkWidget *list_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    if (!app->sh->clipboard_history || app->sh->clipboard_history->len == 0) {
        GtkWidget *empty = gtk_label_new(tr("暂无剪贴板历史"));
        gtk_widget_add_css_class(empty, "dim-label");
        gtk_widget_set_margin_top(empty, 8);
        gtk_widget_set_margin_bottom(empty, 8);
        gtk_box_append(GTK_BOX(list_box), empty);
    } else {
        for (guint i = 0; i < app->sh->clipboard_history->len; i++) {
            const char *text = g_ptr_array_index(app->sh->clipboard_history, i);
            char *preview = clipboard_preview(text);
            GtkWidget *btn = gtk_button_new();
            gtk_widget_add_css_class(btn, "flat");
            GtkWidget *lbl = gtk_label_new(preview);
            g_free(preview);
            gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
            gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
            gtk_label_set_max_width_chars(GTK_LABEL(lbl), 55);
            gtk_widget_set_halign(lbl, GTK_ALIGN_START);
            gtk_button_set_child(GTK_BUTTON(btn), lbl);
            gtk_widget_set_tooltip_text(btn, text);
            g_object_set_data_full(G_OBJECT(btn), "ada-clip-text",
                                   g_strdup(text), g_free);
            g_signal_connect(btn, "clicked",
                             G_CALLBACK(on_paste_history_item), app);
            gtk_box_append(GTK_BOX(list_box), btn);
        }
    }
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(scroll, 360, 220);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list_box);
    gtk_box_append(GTK_BOX(outer), scroll);

    GtkWidget *footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_halign(footer, GTK_ALIGN_END);
    GtkWidget *clear = gtk_button_new_with_label(tr("清空历史"));
    gtk_widget_add_css_class(clear, "flat");
    g_signal_connect(clear, "clicked",
                     G_CALLBACK(on_paste_clear_history), app);
    gtk_box_append(GTK_BOX(footer), clear);
    gtk_box_append(GTK_BOX(outer), footer);

    gtk_popover_set_child(GTK_POPOVER(pop), outer);
    gtk_widget_set_parent(pop, app->paste_button);
    g_signal_connect(pop, "closed", G_CALLBACK(on_paste_popover_closed), app);
    app->paste_popover = pop;
    gtk_popover_popup(GTK_POPOVER(pop));
}

static void on_paste_fetch_done(GObject *source, GAsyncResult *res,
                                gpointer user_data);
static void on_paste_clicked(GtkButton *button, gpointer user_data)
{
    App *app = user_data;
    app->paste_button = GTK_WIDGET(button);
    struct ClipboardWatch *w = app->sh->clip_watch;
    if (w && w->cancel && !w->destroyed) {
        app->sh->paste_target_id = app->tab_id;
        GdkClipboard *cb = gtk_widget_get_clipboard(GTK_WIDGET(button));
        w->pending_reads++;
        gdk_clipboard_read_text_async(cb, w->cancel,
                                      on_paste_fetch_done, w);
    } else {
        show_paste_history_popover(app);
    }
}

static void on_paste_fetch_done(GObject *source, GAsyncResult *res,
                                gpointer user_data)
{
    struct ClipboardWatch *w = user_data;
    char *text = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(source), res, NULL);
    App *app = NULL;
    if (w) {
        if (w->pending_reads > 0)
            w->pending_reads--;
        App *watcher = w->app;
        if (watcher && !w->destroyed && text && *text)
            clipboard_history_push(watcher, text);
        if (watcher && watcher->sh)
            app = tab_find_by_id(watcher, watcher->sh->paste_target_id);
    }
    g_free(text);
    if (w && w->destroyed) {
        clip_watch_maybe_free(w);
        return;
    }
    if (app)
        show_paste_history_popover(app);
}

static void on_clear_input_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    set_input_text(app, "");
    clear_attachments(app);
    gtk_widget_grab_focus(GTK_WIDGET(app->input_view));
}

static void on_command_helper_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    input_append_text(app, "/");
}

static gboolean on_input_drop(GtkDropTarget *target, const GValue *value,
                              double x, double y, gpointer user_data)
{
    (void)target;
    (void)x;
    (void)y;
    App *app = user_data;
    if (!G_VALUE_HOLDS(value, GDK_TYPE_FILE_LIST))
        return FALSE;
    GdkFileList *fl = g_value_get_boxed(value);
    if (!fl)
        return FALSE;
    GSList *files = gdk_file_list_get_files(fl);
    gboolean accepted = FALSE;
    for (GSList *l = files; l; l = l->next) {
        GFile *f = G_FILE(l->data);
        char *path = g_file_get_path(f);
        if (path) {
            attachment_add_file(app, path);
            accepted = TRUE;
        }
        g_free(path);
    }
    return accepted;
}



static App *tab_find_by_session_path(App *app, const char *path)
{
    if (!app || !app->sh || !path || !*path)
        return NULL;
    Shared *sh = app->sh;
    if (!sh->tabs)
        return NULL;
    for (guint i = 0; i < sh->tabs->len; i++) {
        App *tab = g_ptr_array_index(sh->tabs, i);
        const char *cur = tab->state
            ? pi_session_state_session_file(tab->state) : NULL;
        if (cur && g_strcmp0(cur, path) == 0)
            return tab;
        if (tab->view_session_path &&
            g_strcmp0(tab->view_session_path, path) == 0)
            return tab;
    }
    return NULL;
}

static App *tab_find_by_id(App *app, guint id)
{
    if (!app || !app->sh || !app->sh->tabs || id == 0)
        return NULL;
    Shared *sh = app->sh;
    for (guint i = 0; i < sh->tabs->len; i++) {
        App *tab = g_ptr_array_index(sh->tabs, i);
        if (tab->tab_id == id)
            return tab;
    }
    return NULL;
}

static void tab_update_title(App *tab)
{
    if (!tab || !tab->tab_title_label)
        return;
    const char *name = tab->state
        ? pi_session_state_session_name(tab->state) : NULL;
    const char *sf = tab->state
        ? pi_session_state_session_file(tab->state) : NULL;
    if (!sf || !*sf)
        sf = tab->view_session_path;
    char *base = NULL;
    if (sf && *sf && tab->sh && tab->sh->sessions) {
        for (guint i = 0; i < tab->sh->sessions->len; i++) {
            AdaSessionInfo *info = g_ptr_array_index(tab->sh->sessions, i);
            if (info && g_strcmp0(info->path, sf) == 0) {
                base = ada_session_display_name(info);
                break;
            }
        }
    }
    if (!base)
        base = (sf && *sf) ? g_path_get_basename(sf)
                           : g_strdup(tr("新会话"));
    gtk_label_set_text(GTK_LABEL(tab->tab_title_label),
                       (name && *name) ? name : base);
    g_free(base);
}

static void update_empty_state(App *app)
{
    if (!app || !app->sh)
        return;
    Shared *sh = app->sh;
    gboolean has = sh->active_tab != NULL;
    if (sh->empty_placeholder)
        gtk_widget_set_visible(sh->empty_placeholder, !has);
    if (sh->notebook)
        gtk_widget_set_visible(sh->notebook, has);
}

static void sync_active_tab(App *app)
{
    if (!app || !app->sh)
        return;
    Shared *sh = app->sh;
    if (sh->exiting)
        return;
    App *tab = NULL;
    if (sh->notebook) {
        GtkNotebook *nb = GTK_NOTEBOOK(sh->notebook);
        int idx = gtk_notebook_get_current_page(nb);
        if (idx >= 0) {
            GtkWidget *page = gtk_notebook_get_nth_page(nb, idx);
            if (page)
                tab = g_object_get_data(G_OBJECT(page), "ada-tab");
        }
    }
    sh->active_tab = tab;
    update_empty_state(app);
    update_session_current_row(app);
    if (tab) {
        tab_update_title(tab);
        schedule_refresh(tab);
    }
}

static void tab_activate(App *tab)
{
    if (!tab || !tab->sh || !tab->page)
        return;
    Shared *sh = tab->sh;
    if (sh->exiting)
        return;
    if (sh->notebook) {
        GtkNotebook *nb = GTK_NOTEBOOK(sh->notebook);
        int idx = gtk_notebook_page_num(nb, tab->page);
        if (idx >= 0)
            gtk_notebook_set_current_page(nb, idx);
    }
    sh->active_tab = tab;
    update_empty_state(tab);
    update_session_current_row(tab);
    tab_update_title(tab);
    if (tab->input_view)
        gtk_widget_grab_focus(GTK_WIDGET(tab->input_view));
}

static void tab_cleanup(App *tab)
{
    if (!tab)
        return;
    if (tab->refresh_id) {
        g_source_remove(tab->refresh_id);
        tab->refresh_id = 0;
    }
    if (tab->scroll_id) {
        g_source_remove(tab->scroll_id);
        tab->scroll_id = 0;
    }
    history_reset(tab);
    if (tab->notice_timeout_id) {
        g_source_remove(tab->notice_timeout_id);
        tab->notice_timeout_id = 0;
    }
    if (tab->ext_ui) {
        extension_ui_destroy(tab->ext_ui);
        tab->ext_ui = NULL;
    }
    if (tab->bash_panel) {
        bash_panel_reset(tab->bash_panel);
        bash_panel_destroy(tab->bash_panel);
        tab->bash_panel = NULL;
    }
    if (tab->client) {
        pi_client_shutdown(tab->client, 200);
        pi_client_free(tab->client);
        tab->client = NULL;
        tab->state = NULL;
    }
    clear_attachments(tab);
    if (tab->attach_chips)
        g_ptr_array_free(tab->attach_chips, TRUE);
    if (tab->attachments)
        g_ptr_array_free(tab->attachments, TRUE);
    g_free(tab->view_session_path);
    g_free(tab->current_cwd);
    g_free(tab->switch_prev_path);
    g_free(tab->switch_prev_cwd);
    if (tab->sys_line)
        g_string_free(tab->sys_line, TRUE);
    if (tab->transcript)
        g_string_free(tab->transcript, TRUE);
    if (tab->models)
        g_ptr_array_free(tab->models, TRUE);
    if (tab->thinking_levels)
        g_ptr_array_free(tab->thinking_levels, TRUE);
    if (tab->command_names)
        g_ptr_array_free(tab->command_names, TRUE);
    if (tab->stats_text)
        g_string_free(tab->stats_text, TRUE);
    if (tab->input_history)
        g_ptr_array_free(tab->input_history, TRUE);
    g_free(tab->history_draft);
    if (tab->session_file)
        g_string_free(tab->session_file, TRUE);
    free_pi_argv(tab->pi_argv);
    g_free(tab->ext_status_text);
    g_free(tab->pending_thinking_level);
    tab->view_session_path = NULL;
    tab->current_cwd = NULL;
    tab->switch_prev_path = NULL;
    tab->switch_prev_cwd = NULL;
    tab->sys_line = NULL;
    tab->transcript = NULL;
    tab->models = NULL;
    tab->thinking_levels = NULL;
    tab->command_names = NULL;
    tab->stats_text = NULL;
    tab->input_history = NULL;
    tab->history_draft = NULL;
    tab->session_file = NULL;
    tab->pi_argv = NULL;
    tab->ext_status_text = NULL;
    tab->pending_thinking_level = NULL;
    tab->attach_chips = NULL;
    tab->attachments = NULL;
}

static void on_tab_close_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    tab_close(user_data);
}

static void tab_close(App *tab)
{
    if (!tab || !tab->sh || tab->closing)
        return;
    Shared *sh = tab->sh;
    if (tab->state && pi_session_state_status(tab->state) == PI_AGENT_RUNNING) {
        show_error_line(tab, tr("关闭标签页"), tr("当前会话正在运行，请先停止"));
        return;
    }
    tab->closing = TRUE;
    for (GSList *l = sh->async_ctxs; l; ) {
        AsyncCtx *ctx = l->data;
        GSList *next = l->next;
        if (ctx && ctx->app == tab) {
            ctx->app = NULL;
            ctx->link = NULL;
            sh->async_ctxs = g_slist_delete_link(sh->async_ctxs, l);
        }
        l = next;
    }
    gint idx = -1;
    if (sh->notebook && tab->page)
        idx = gtk_notebook_page_num(GTK_NOTEBOOK(sh->notebook), tab->page);
    tab_cleanup(tab);
    if (sh->tabs) {
        for (guint i = 0; i < sh->tabs->len; i++) {
            if (g_ptr_array_index(sh->tabs, i) == tab) {
                g_ptr_array_remove_index(sh->tabs, i);
                break;
            }
        }
    }
    if (idx >= 0 && sh->notebook)
        gtk_notebook_remove_page(GTK_NOTEBOOK(sh->notebook), idx);
    if (sh->active_tab == tab)
        sh->active_tab = NULL;
    g_free(tab);
    sync_active_tab(sh->shell);
}

static App *tab_create(App *app)
{
    if (!app || !app->sh)
        return NULL;
    Shared *sh = app->sh;
    App *tab = g_new0(App, 1);
    tab->sh = sh;
    tab->tab_id = ++sh->next_tab_id;
    tab->models = g_ptr_array_new_with_free_func(model_info_free);
    tab->thinking_levels = g_ptr_array_new_with_free_func(g_free);
    tab->command_names = g_ptr_array_new_with_free_func(g_free);
    tab->stats_text = g_string_new(NULL);
    tab->input_history = g_ptr_array_new_with_free_func(g_free);
    tab->transcript = g_string_new(NULL);
    tab->sys_line = g_string_new(NULL);
    tab->session_file = g_string_new(NULL);
    tab->attachments = g_ptr_array_new_with_free_func(ada_attachment_free);
    tab->attach_chips = g_ptr_array_new();
    tab->current_cwd = (sh->config.cwd && *sh->config.cwd)
        ? g_strdup(sh->config.cwd) : g_get_current_dir();
    tab->populating_models = TRUE;

    tab->conversation_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_vexpand(tab->conversation_box, TRUE);
    gtk_widget_set_hexpand(tab->conversation_box, TRUE);
    tab->page = tab->conversation_box;

    /* Toolbar */
    GtkWidget *toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    tab->model_dropdown = GTK_DROP_DOWN(gtk_drop_down_new(NULL, NULL));
    gtk_widget_set_size_request(GTK_WIDGET(tab->model_dropdown), 220, -1);
    g_signal_connect(tab->model_dropdown, "notify::selected",
                     G_CALLBACK(on_model_selected), tab);
    gtk_box_append(GTK_BOX(toolbar), GTK_WIDGET(tab->model_dropdown));

    GtkStringList *tlist = gtk_string_list_new(NULL);
    tab->thinking_dropdown = GTK_DROP_DOWN(
        gtk_drop_down_new(G_LIST_MODEL(tlist), NULL));
    gtk_widget_set_size_request(GTK_WIDGET(tab->thinking_dropdown), 110, -1);
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->thinking_dropdown),
                                tr("当前模型支持的思考等级（加载中）"));
    g_signal_connect(tab->thinking_dropdown, "notify::selected",
                     G_CALLBACK(on_thinking_selected), tab);
    gtk_box_append(GTK_BOX(toolbar), GTK_WIDGET(tab->thinking_dropdown));

    tab->auto_compact_check = GTK_CHECK_BUTTON(
        gtk_check_button_new_with_label(tr("自动压缩")));
    gtk_check_button_set_active(tab->auto_compact_check, TRUE);
    g_signal_connect(tab->auto_compact_check, "toggled",
                     G_CALLBACK(on_auto_compact_toggled), tab);
    gtk_box_append(GTK_BOX(toolbar), GTK_WIDGET(tab->auto_compact_check));

    tab->auto_retry_check = GTK_CHECK_BUTTON(
        gtk_check_button_new_with_label(tr("自动重试")));
    gtk_check_button_set_active(tab->auto_retry_check, TRUE);
    g_signal_connect(tab->auto_retry_check, "toggled",
                     G_CALLBACK(on_auto_retry_toggled), tab);
    gtk_box_append(GTK_BOX(toolbar), GTK_WIDGET(tab->auto_retry_check));

    tab->status_label = GTK_LABEL(gtk_label_new("idle"));
    gtk_widget_set_hexpand(GTK_WIDGET(tab->status_label), TRUE);
    gtk_label_set_ellipsize(tab->status_label, PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(tab->status_label, 0.0f);
    gtk_box_append(GTK_BOX(toolbar), GTK_WIDGET(tab->status_label));

    tab->stats_label = GTK_LABEL(gtk_label_new(""));
    gtk_label_set_ellipsize(tab->stats_label, PANGO_ELLIPSIZE_END);
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->stats_label),
                                tr("会话 token / 成本统计"));
    gtk_box_append(GTK_BOX(toolbar), GTK_WIDGET(tab->stats_label));

    tab->stop_button = GTK_BUTTON(ada_icon_button_new("stop", tr("停止当前生成")));
    gtk_widget_set_sensitive(GTK_WIDGET(tab->stop_button), FALSE);
    g_signal_connect(tab->stop_button, "clicked", G_CALLBACK(on_stop_clicked), tab);
    gtk_box_append(GTK_BOX(toolbar), GTK_WIDGET(tab->stop_button));

    tab->restart_button = GTK_BUTTON(ada_icon_button_new("restart", tr("重启 PI 进程")));
    gtk_widget_set_sensitive(GTK_WIDGET(tab->restart_button), FALSE);
    g_signal_connect(tab->restart_button, "clicked",
                     G_CALLBACK(on_restart_clicked), tab);
    gtk_box_append(GTK_BOX(toolbar), GTK_WIDGET(tab->restart_button));
    tab->main_toolbar = toolbar;
    gtk_box_append(GTK_BOX(tab->conversation_box), toolbar);

    tab->chat_scroll = GTK_SCROLLED_WINDOW(gtk_scrolled_window_new());
    gtk_widget_set_vexpand(GTK_WIDGET(tab->chat_scroll), TRUE);
    gtk_widget_set_hexpand(GTK_WIDGET(tab->chat_scroll), TRUE);
    gtk_scrolled_window_set_policy(tab->chat_scroll, GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    tab->chat_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_add_css_class(tab->chat_box, "ada-chat-box");
    gtk_widget_set_focusable(tab->chat_box, TRUE);
    gtk_widget_set_hexpand(tab->chat_box, TRUE);
    gtk_widget_set_valign(tab->chat_box, GTK_ALIGN_START);
    gtk_widget_set_margin_top(tab->chat_box, 10);
    gtk_widget_set_margin_bottom(tab->chat_box, 10);
    gtk_widget_set_margin_start(tab->chat_box, 6);
    gtk_widget_set_margin_end(tab->chat_box, 6);

    GtkEventController *chat_key = gtk_event_controller_key_new();
    g_signal_connect(chat_key, "key-pressed",
                     G_CALLBACK(on_chat_key_pressed), tab);
    gtk_widget_add_controller(tab->chat_box, chat_key);

    GtkEventController *chat_scroll_ctl = gtk_event_controller_scroll_new(
        GTK_EVENT_CONTROLLER_SCROLL_VERTICAL |
        GTK_EVENT_CONTROLLER_SCROLL_DISCRETE);
    g_signal_connect(chat_scroll_ctl, "scroll",
                     G_CALLBACK(on_chat_scroll), tab);
    gtk_widget_add_controller(tab->chat_box, chat_scroll_ctl);

    GtkGesture *pan = gtk_gesture_drag_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(pan), GDK_BUTTON_MIDDLE);
    g_signal_connect(pan, "drag-begin", G_CALLBACK(on_pan_begin), tab);
    g_signal_connect(pan, "drag-update", G_CALLBACK(on_pan_update), tab);
    gtk_widget_add_controller(tab->chat_box, GTK_EVENT_CONTROLLER(pan));

    GtkGesture *click = gtk_gesture_click_new();
    g_signal_connect(click, "released", G_CALLBACK(on_chat_click_released), tab);
    gtk_widget_add_controller(tab->chat_box, GTK_EVENT_CONTROLLER(click));

    gtk_scrolled_window_set_child(tab->chat_scroll, tab->chat_box);
    for (GtkWidget *child = gtk_widget_get_first_child(
             GTK_WIDGET(tab->chat_scroll));
         child; child = gtk_widget_get_next_sibling(child)) {
        if (GTK_IS_VIEWPORT(child)) {
            gtk_viewport_set_scroll_to_focus(GTK_VIEWPORT(child), FALSE);
            break;
        }
    }
    GtkAdjustment *vadj = gtk_scrolled_window_get_vadjustment(tab->chat_scroll);
    if (vadj) {
        g_signal_connect(vadj, "changed",
                         G_CALLBACK(on_chat_vadj_changed), tab);
        g_signal_connect(vadj, "value-changed",
                         G_CALLBACK(on_chat_vadj_value_changed), tab);
    }
    gtk_box_append(GTK_BOX(tab->conversation_box), GTK_WIDGET(tab->chat_scroll));

    /* Bottom layer: notice + attachments + composer toolbar + input */
    GtkWidget *composer_area = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);

    tab->notice_label = GTK_LABEL(gtk_label_new(""));
    gtk_label_set_xalign(tab->notice_label, 0.0f);
    gtk_label_set_ellipsize(tab->notice_label, PANGO_ELLIPSIZE_END);
    gtk_widget_set_margin_start(GTK_WIDGET(tab->notice_label), 10);
    gtk_widget_set_margin_end(GTK_WIDGET(tab->notice_label), 10);
    gtk_widget_add_css_class(GTK_WIDGET(tab->notice_label), "dim-label");
    gtk_widget_add_css_class(GTK_WIDGET(tab->notice_label), "ada-session-meta");
    gtk_widget_set_visible(GTK_WIDGET(tab->notice_label), FALSE);
    gtk_box_append(GTK_BOX(composer_area), GTK_WIDGET(tab->notice_label));

    tab->attach_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_visible(tab->attach_box, FALSE);
    gtk_box_append(GTK_BOX(composer_area), tab->attach_box);

    GtkWidget *composer_toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_add_css_class(composer_toolbar, "ada-composer-toolbar");
    GtkWidget *cwd_btn = gtk_button_new();
    tab->cwd_button = cwd_btn;
    gtk_widget_add_css_class(cwd_btn, "flat");
    gtk_widget_add_css_class(cwd_btn, "ada-cwd-button");
    GtkWidget *cwd_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    gtk_box_append(GTK_BOX(cwd_box), ada_icon_new("folder", 16));
    tab->cwd_button_label = gtk_label_new("");
    gtk_label_set_ellipsize(GTK_LABEL(tab->cwd_button_label),
                            PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_max_width_chars(GTK_LABEL(tab->cwd_button_label), 32);
    gtk_label_set_xalign(GTK_LABEL(tab->cwd_button_label), 0.0f);
    gtk_box_append(GTK_BOX(cwd_box), tab->cwd_button_label);
    gtk_button_set_child(GTK_BUTTON(cwd_btn), cwd_box);
    g_signal_connect(cwd_btn, "clicked",
                     G_CALLBACK(on_cwd_button_clicked), tab);
    gtk_box_append(GTK_BOX(composer_toolbar), cwd_btn);
    GtkWidget *cwd_sep = gtk_separator_new(GTK_ORIENTATION_VERTICAL);
    gtk_widget_set_margin_start(cwd_sep, 2);
    gtk_widget_set_margin_end(cwd_sep, 2);
    gtk_box_append(GTK_BOX(composer_toolbar), cwd_sep);
    GtkWidget *btn_img = ada_icon_button_new_themed("image", tr("上传图片"),
                                                    tr("选择图片附件（也可拖拽图片到输入区）"));
    g_signal_connect(btn_img, "clicked", G_CALLBACK(on_attach_clicked), tab);
    gtk_box_append(GTK_BOX(composer_toolbar), btn_img);
    GtkWidget *btn_file = ada_icon_button_new_themed("file", tr("上传文件"),
                                                     tr("选择文件并插入 @路径 引用"));
    g_signal_connect(btn_file, "clicked", G_CALLBACK(on_upload_file_clicked), tab);
    gtk_box_append(GTK_BOX(composer_toolbar), btn_file);
    GtkWidget *btn_cmd = ada_icon_button_new_themed("tool", tr("命令"),
                                                    tr("插入 / 斜杠命令（Tab 可补全）"));
    g_signal_connect(btn_cmd, "clicked", G_CALLBACK(on_command_helper_clicked), tab);
    gtk_box_append(GTK_BOX(composer_toolbar), btn_cmd);
    GtkWidget *btn_paste = ada_icon_button_new_themed("paste", tr("粘贴"),
                                                      tr("粘贴剪贴板文本到输入框"));
    g_signal_connect(btn_paste, "clicked", G_CALLBACK(on_paste_clicked), tab);
    gtk_box_append(GTK_BOX(composer_toolbar), btn_paste);
    GtkWidget *btn_clear = ada_icon_button_new_themed("delete", tr("清空"),
                                                      tr("清空输入内容和附件"));
    g_signal_connect(btn_clear, "clicked", G_CALLBACK(on_clear_input_clicked), tab);
    gtk_box_append(GTK_BOX(composer_toolbar), btn_clear);
    gtk_box_append(GTK_BOX(composer_area), composer_toolbar);
    update_cwd_button(tab);

    GtkWidget *input_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *input_scroll = gtk_scrolled_window_new();
    gtk_widget_add_css_class(input_scroll, "ada-input-frame");
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(input_scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(input_scroll, -1, 92);
    gtk_widget_set_hexpand(input_scroll, TRUE);
    tab->input_view = GTK_TEXT_VIEW(gtk_text_view_new());
    gtk_text_view_set_wrap_mode(tab->input_view, GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(tab->input_view, 10);
    gtk_text_view_set_right_margin(tab->input_view, 8);
    gtk_text_view_set_top_margin(tab->input_view, 8);
    gtk_text_view_set_bottom_margin(tab->input_view, 8);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(input_scroll),
                                  GTK_WIDGET(tab->input_view));
    GtkTextBuffer *input_buf = gtk_text_view_get_buffer(tab->input_view);
    g_signal_connect(input_buf, "changed",
                     G_CALLBACK(on_input_buffer_changed), tab);
    GtkWidget *input_overlay = gtk_overlay_new();
    gtk_widget_set_hexpand(input_overlay, TRUE);
    gtk_overlay_set_child(GTK_OVERLAY(input_overlay), input_scroll);
    GtkWidget *placeholder = gtk_label_new(
        tr("输入消息…（Enter 发送，Shift+Enter 换行）"));
    gtk_label_set_xalign(GTK_LABEL(placeholder), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(placeholder), PANGO_ELLIPSIZE_END);
    gtk_widget_set_halign(placeholder, GTK_ALIGN_FILL);
    gtk_widget_set_valign(placeholder, GTK_ALIGN_START);
    gtk_widget_set_margin_start(placeholder, 14);
    gtk_widget_set_margin_end(placeholder, 10);
    gtk_widget_set_margin_top(placeholder, 10);
    gtk_widget_set_can_target(placeholder, FALSE);
    gtk_widget_add_css_class(placeholder, "dim-label");
    gtk_widget_add_css_class(placeholder, "ada-input-placeholder");
    gtk_overlay_add_overlay(GTK_OVERLAY(input_overlay), placeholder);
    tab->input_placeholder = placeholder;
    GtkEventController *keyctl = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(
        keyctl, GTK_PHASE_CAPTURE);
    g_signal_connect(keyctl, "key-pressed",
                     G_CALLBACK(on_input_key_pressed), tab);
    gtk_widget_add_controller(GTK_WIDGET(tab->input_view), keyctl);
    GtkDropTarget *drop = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY);
    g_signal_connect(drop, "drop", G_CALLBACK(on_input_drop), tab);
    gtk_widget_add_controller(GTK_WIDGET(tab->input_view),
                              GTK_EVENT_CONTROLLER(drop));

    GtkWidget *send_btn = gtk_button_new();
    tab->send_button = GTK_BUTTON(send_btn);
    gtk_widget_add_css_class(send_btn, "ada-send-button");
    gtk_widget_set_tooltip_text(send_btn, tr("发送 (Enter)"));
    gtk_widget_set_size_request(send_btn, 78, 92);
    gtk_widget_set_valign(send_btn, GTK_ALIGN_FILL);
    GtkWidget *send_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_halign(send_box, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(send_box, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(send_box), ada_icon_new("send", 22));
    GtkWidget *send_lbl = gtk_label_new(tr("发送"));
    gtk_box_append(GTK_BOX(send_box), send_lbl);
    gtk_button_set_child(GTK_BUTTON(send_btn), send_box);
    g_signal_connect(tab->send_button, "clicked", G_CALLBACK(on_send_clicked), tab);
    gtk_box_append(GTK_BOX(input_box), input_overlay);
    gtk_box_append(GTK_BOX(input_box), send_btn);
    gtk_box_append(GTK_BOX(composer_area), input_box);
    gtk_box_append(GTK_BOX(tab->conversation_box), composer_area);

    tab->bash_panel = bash_panel_new(bash_panel_send_from_app,
                                     bash_panel_abort_from_app, tab);
    gtk_box_append(GTK_BOX(tab->conversation_box),
                   bash_panel_widget(tab->bash_panel));

    /* Extension UI protocol for this tab */
    tab->populating_models = FALSE;
    ExtensionUiCallbacks ext_cbs;
    memset(&ext_cbs, 0, sizeof(ext_cbs));
    ext_cbs.on_notify = ext_on_notify;
    ext_cbs.on_set_title = ext_on_set_title;
    ext_cbs.on_set_editor_text = ext_on_set_editor_text;
    ext_cbs.on_set_status = ext_on_set_status;
    ext_cbs.on_dialog_reply = ext_on_dialog_reply;
    tab->ext_ui = extension_ui_new(sh->window, ext_send_response, tab,
                                   &ext_cbs, tab);

    /* Tab header with title + close button */
    tab->tab_header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget *title_lbl = gtk_label_new(tr("新会话"));
    gtk_label_set_xalign(GTK_LABEL(title_lbl), 0.0f);
    gtk_label_set_width_chars(GTK_LABEL(title_lbl), 8);
    gtk_label_set_max_width_chars(GTK_LABEL(title_lbl), 24);
    gtk_label_set_ellipsize(GTK_LABEL(title_lbl), PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(title_lbl, "ada-tab-title");
    tab->tab_title_label = title_lbl;
    gtk_box_append(GTK_BOX(tab->tab_header), title_lbl);
    GtkWidget *close_btn = ada_icon_button_new("close", tr("关闭标签页"));
    gtk_widget_add_css_class(close_btn, "flat");
    g_signal_connect(close_btn, "clicked",
                     G_CALLBACK(on_tab_close_clicked), tab);
    gtk_box_append(GTK_BOX(tab->tab_header), close_btn);

    g_object_set_data(G_OBJECT(tab->page), "ada-tab", tab);
    gtk_notebook_append_page(GTK_NOTEBOOK(sh->notebook), tab->page,
                             tab->tab_header);
    g_ptr_array_add(sh->tabs, tab);
    set_session_active(tab, TRUE);
    tab_update_title(tab);
    return tab;
}

static void open_session_in_tab(App *app, const AdaSessionInfo *info)
{
    if (!app || !app->sh || !info || !info->path)
        return;
    App *tab = tab_create(app);
    if (!tab)
        return;
    tab->session_generation++;
    tab->assistant_live = FALSE;
    tab->switch_syncing = FALSE;
    g_free(tab->view_session_path);
    tab->view_session_path = g_strdup(info->path);
    set_session_active(tab, TRUE);
    history_show_tail(tab, info->path, tab->session_generation);
    tab_activate(tab);
    update_cwd_button(tab);
    restart_pi_process(tab, info->path, info->cwd);
}

static void on_notebook_switch_page(GtkNotebook *nb, GtkWidget *page,
                                    guint num, gpointer user_data)
{
    (void)nb;
    (void)page;
    (void)num;
    sync_active_tab(user_data);
}

static void activate(GtkApplication *gtk_app, gpointer user_data)
{
    (void)user_data;

    Shared *sh = g_new0(Shared, 1);
    sh->gtk_app = gtk_app;
    ada_config_init(&sh->config);
    ada_config_load(&sh->config);
    sh->font_size = sh->config.font_size;
    sh->tabs = g_ptr_array_new();
    App *shell = g_new0(App, 1);
    shell->sh = sh;
    sh->shell = shell;
    sh->clipboard_history = g_ptr_array_new_with_free_func(g_free);
    clipboard_history_load(shell);
    sh->clip_watch = g_new0(struct ClipboardWatch, 1);
    sh->clip_watch->app = shell;
    sh->clip_watch->cancel = g_cancellable_new();

    GtkWidget *window = gtk_application_window_new(gtk_app);
    sh->window = GTK_WINDOW(window);
    gtk_window_set_title(sh->window, tr("派派AI助手"));
    gtk_window_set_default_size(sh->window,
                                sh->config.window_width > 0 ? sh->config.window_width : 1200,
                                sh->config.window_height > 0 ? sh->config.window_height : 800);
    GtkIconTheme *icon_theme = gtk_icon_theme_get_for_display(gdk_display_get_default());
    if (icon_theme)
        gtk_icon_theme_add_resource_path(icon_theme,
                                         "/com/paipai/PaipaiAIAssistant/icon-theme");
    gtk_window_set_icon_name(sh->window, "paipai-ai-assistant");
    gtk_window_set_default_icon_name("paipai-ai-assistant");
    g_signal_connect(window, "destroy", G_CALLBACK(on_window_destroy), shell);
    g_signal_connect(window, "close-request", G_CALLBACK(window_close_request), shell);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(root, 6);
    gtk_widget_set_margin_bottom(root, 6);
    gtk_widget_set_margin_start(root, 6);
    gtk_widget_set_margin_end(root, 6);
    gtk_window_set_child(sh->window, root);

    GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_vexpand(paned, TRUE);

    GtkWidget *sidebar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_size_request(sidebar, 250, -1);
    GtkWidget *sb_header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget *new_btn = ada_icon_button_new_themed(
        "new-session", tr("在选定目录新建会话"),
        tr("在选定目录新建会话 (Ctrl+N)"));
    gtk_widget_set_hexpand(new_btn, TRUE);
    g_signal_connect(new_btn, "clicked", G_CALLBACK(on_new_session_clicked), shell);
    gtk_box_append(GTK_BOX(sb_header), new_btn);
    GtkWidget *refresh_sessions = ada_icon_button_new("refresh", tr("刷新会话列表"));
    g_signal_connect(refresh_sessions, "clicked",
                     G_CALLBACK(on_sessions_refresh_clicked), shell);
    gtk_box_append(GTK_BOX(sb_header), refresh_sessions);
    gtk_box_append(GTK_BOX(sidebar), sb_header);

    GtkWidget *search = gtk_search_entry_new();
    sh->session_search = GTK_EDITABLE(search);
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(search), tr("搜索会话…"));
    g_signal_connect(search, "search-changed",
                     G_CALLBACK(on_session_search_changed), shell);
    gtk_box_append(GTK_BOX(sidebar), search);

    sh->session_list = GTK_LIST_BOX(gtk_list_box_new());
    gtk_list_box_set_selection_mode(sh->session_list, GTK_SELECTION_NONE);
    gtk_list_box_set_activate_on_single_click(sh->session_list, TRUE);
    g_signal_connect(sh->session_list, "row-activated",
                     G_CALLBACK(on_session_row_activated), shell);
    GtkWidget *sb_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sb_scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(sb_scroll, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sb_scroll),
                                  GTK_WIDGET(sh->session_list));
    gtk_box_append(GTK_BOX(sidebar), sb_scroll);

    GtkWidget *plugin_btn = ada_icon_button_new_themed("plugin", tr("插件 / 扩展"),
                                                       tr("管理 PI 插件与扩展包"));
    g_signal_connect_swapped(plugin_btn, "clicked",
                             G_CALLBACK(open_plugin_dialog), shell);
    gtk_box_append(GTK_BOX(sidebar), plugin_btn);
    GtkWidget *sb_footer = gtk_label_new(tr("左键切换会话，右键重命名/删除"));
    gtk_widget_add_css_class(sb_footer, "dim-label");
    gtk_widget_add_css_class(sb_footer, "ada-session-meta");
    gtk_box_append(GTK_BOX(sidebar), sb_footer);
    gtk_paned_set_start_child(GTK_PANED(paned), sidebar);
    gtk_paned_set_resize_start_child(GTK_PANED(paned), FALSE);
    gtk_paned_set_shrink_start_child(GTK_PANED(paned), FALSE);

    GtkWidget *right = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_vexpand(right, TRUE);
    gtk_widget_set_hexpand(right, TRUE);
    gtk_widget_set_vexpand(sidebar, TRUE);

    sh->empty_placeholder = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_halign(sh->empty_placeholder, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(sh->empty_placeholder, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand(sh->empty_placeholder, TRUE);
    gtk_widget_set_hexpand(sh->empty_placeholder, TRUE);
    GtkWidget *empty_icon = ada_icon_new("chat", 48);
    gtk_widget_set_halign(empty_icon, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(empty_icon, "dim-label");
    gtk_box_append(GTK_BOX(sh->empty_placeholder), empty_icon);
    GtkWidget *empty_lbl = gtk_label_new(
        tr("请选择左侧会话，或点击“在选定目录新建会话”开始"));
    gtk_label_set_wrap(GTK_LABEL(empty_lbl), TRUE);
    gtk_label_set_justify(GTK_LABEL(empty_lbl), GTK_JUSTIFY_CENTER);
    gtk_label_set_max_width_chars(GTK_LABEL(empty_lbl), 36);
    gtk_widget_add_css_class(empty_lbl, "dim-label");
    gtk_box_append(GTK_BOX(sh->empty_placeholder), empty_lbl);
    gtk_box_append(GTK_BOX(right), sh->empty_placeholder);

    sh->notebook = gtk_notebook_new();
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(sh->notebook), TRUE);
    gtk_notebook_set_show_border(GTK_NOTEBOOK(sh->notebook), FALSE);
    gtk_widget_set_vexpand(sh->notebook, TRUE);
    gtk_widget_set_hexpand(sh->notebook, TRUE);
    g_signal_connect(sh->notebook, "switch-page",
                     G_CALLBACK(on_notebook_switch_page), shell);
    gtk_box_append(GTK_BOX(right), sh->notebook);

    gtk_paned_set_end_child(GTK_PANED(paned), right);
    gtk_paned_set_resize_end_child(GTK_PANED(paned), TRUE);
    gtk_box_append(GTK_BOX(root), paned);

    sh->css_provider = gtk_css_provider_new();
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(), GTK_STYLE_PROVIDER(sh->css_provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    apply_font_size(shell);

    if (sh->clip_watch) {
        GdkClipboard *clipboard = gdk_display_get_clipboard(
            gdk_display_get_default());
        sh->clip_watch->clipboard = g_object_ref(clipboard);
        sh->clip_watch->changed_handler_id =
            g_signal_connect(clipboard, "changed",
                             G_CALLBACK(on_clipboard_changed), sh->clip_watch);
    }

    sessions_reload(shell);
    update_empty_state(shell);
    update_session_current_row(shell);
    gtk_window_present(sh->window);
}

int main(int argc, char **argv)
{
    /* GTK4's default GL renderer falls back to llvmpipe on many VMs/remote
     * desktops, which adds tens of MB of driver heaps and is fragile with
     * very tall scrolled widget trees. The Cairo renderer is much leaner for
     * a text-heavy chat UI; an explicit GSK_RENDERER env var still wins. */
    if (!g_getenv("GSK_RENDERER"))
        g_setenv("GSK_RENDERER", "cairo", TRUE);
    ada_i18n_init(&argc, &argv);
    g_set_application_name(tr("派派AI助手"));
    GApplicationFlags flags = G_APPLICATION_DEFAULT_FLAGS;
    if (g_getenv("ADA_ALLOW_MULTI"))
        flags |= G_APPLICATION_NON_UNIQUE;
    GtkApplication *app = gtk_application_new("com.paipai.PaipaiAIAssistant", flags);
    g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return status;
}
