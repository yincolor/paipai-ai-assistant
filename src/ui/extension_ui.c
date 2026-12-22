#include "ui/extension_ui.h"
#include "i18n.h"

#include <string.h>

#include "pi_core/json_util.h"

typedef struct {
    ExtensionUi *ui;
    GtkWindow *window;
    char *id;
    char *method;
    gboolean replied;
} DialogCtx;

struct ExtensionUi {
    GtkWindow *parent;
    ExtensionUiSendFn send_fn;
    gpointer send_ud;
    ExtensionUiCallbacks cbs;
    gpointer cbs_ud;
    GPtrArray *dialogs; /* DialogCtx* (owned via window destroy data) */
};

static void dialog_ctx_free(DialogCtx *ctx)
{
    if (!ctx)
        return;
    g_free(ctx->id);
    g_free(ctx->method);
    g_free(ctx);
}

static void send_response(DialogCtx *ctx, JsonObject *payload)
{
    if (!ctx || ctx->replied)
        return;
    ctx->replied = TRUE;
    if (ctx->ui && ctx->ui->send_fn)
        ctx->ui->send_fn(ctx->id, payload, ctx->ui->send_ud);
    if (ctx->ui && ctx->ui->cbs.on_dialog_reply) {
        gboolean is_cancel = pi_json_obj_get_bool(payload, "cancelled", FALSE);
        const char *value = pi_json_obj_get_string(payload, "value");
        ctx->ui->cbs.on_dialog_reply(ctx->method, value, is_cancel,
                                     ctx->ui->cbs_ud);
    }
}

static void close_dialog(DialogCtx *ctx);

static void reply_and_close(DialogCtx *ctx, JsonObject *payload)
{
    if (!ctx)
        return;
    send_response(ctx, payload);
    close_dialog(ctx);
}

static void close_dialog(DialogCtx *ctx)
{
    if (!ctx || !ctx->window)
        return;
    GtkWindow *win = ctx->window;
    ctx->window = NULL;
    if (ctx->ui && ctx->ui->dialogs)
        g_ptr_array_remove(ctx->ui->dialogs, ctx);
    gtk_window_destroy(win);
}

static gboolean on_dialog_close_request(GtkWindow *window, gpointer user_data)
{
    (void)window;
    DialogCtx *ctx = user_data;
    if (!ctx->replied) {
        JsonObject *payload = json_object_new();
        json_object_set_boolean_member(payload, "cancelled", TRUE);
        send_response(ctx, payload);
        json_object_unref(payload);
    }
    if (ctx->ui && ctx->ui->dialogs)
        g_ptr_array_remove(ctx->ui->dialogs, ctx);
    ctx->window = NULL;
    return FALSE; /* allow default destroy */
}

static void on_destroy_notify(gpointer data, GObject *where_the_object_was)
{
    (void)where_the_object_was;
    DialogCtx *ctx = data;
    if (ctx->ui && ctx->ui->dialogs)
        g_ptr_array_remove(ctx->ui->dialogs, ctx);
    dialog_ctx_free(ctx);
}

static void on_confirm_yes(GtkButton *button, gpointer user_data)
{
    (void)button;
    DialogCtx *ctx = user_data;
    JsonObject *payload = json_object_new();
    json_object_set_boolean_member(payload, "confirmed", TRUE);
    reply_and_close(ctx, payload);
    json_object_unref(payload);
}

static void on_confirm_no(GtkButton *button, gpointer user_data)
{
    (void)button;
    DialogCtx *ctx = user_data;
    JsonObject *payload = json_object_new();
    json_object_set_boolean_member(payload, "confirmed", FALSE);
    reply_and_close(ctx, payload);
    json_object_unref(payload);
}

static void on_cancel_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    DialogCtx *ctx = user_data;
    JsonObject *payload = json_object_new();
    json_object_set_boolean_member(payload, "cancelled", TRUE);
    reply_and_close(ctx, payload);
    json_object_unref(payload);
}

static void on_select_option(GtkButton *button, gpointer user_data)
{
    DialogCtx *ctx = user_data;
    const char *value = g_object_get_data(G_OBJECT(button), "ada-option");
    JsonObject *payload = json_object_new();
    if (value)
        json_object_set_string_member(payload, "value", value);
    else
        json_object_set_boolean_member(payload, "cancelled", TRUE);
    reply_and_close(ctx, payload);
    json_object_unref(payload);
}

static void on_text_submit(GtkButton *button, gpointer user_data)
{
    (void)button;
    DialogCtx *ctx = user_data;
    GtkWidget *input = g_object_get_data(G_OBJECT(ctx->window), "ada-input");
    GtkTextBuffer *buf = input ? gtk_text_view_get_buffer(GTK_TEXT_VIEW(input)) : NULL;
    char *text = NULL;
    if (buf) {
        GtkTextIter start, end;
        gtk_text_buffer_get_bounds(buf, &start, &end);
        text = gtk_text_buffer_get_text(buf, &start, &end, FALSE);
    }
    JsonObject *payload = json_object_new();
    json_object_set_string_member(payload, "value", text ? text : "");
    g_free(text);
    reply_and_close(ctx, payload);
    json_object_unref(payload);
}

static GtkWidget *make_label_wrapped(const char *text)
{
    GtkWidget *label = gtk_label_new(text ? text : "");
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(label), FALSE);
    return label;
}

static void add_cancel_button(GtkWidget *box, DialogCtx *ctx)
{
    GtkWidget *btn = gtk_button_new_with_label(tr("取消"));
    g_signal_connect(btn, "clicked", G_CALLBACK(on_cancel_clicked), ctx);
    gtk_box_append(GTK_BOX(box), btn);
}

static GtkWindow *create_dialog_window(ExtensionUi *ui, DialogCtx *ctx,
                                       const char *title, int width, int height)
{
    GtkWidget *win = gtk_window_new();
    gtk_window_set_transient_for(GTK_WINDOW(win), ui->parent);
    gtk_window_set_modal(GTK_WINDOW(win), TRUE);
    gtk_window_set_title(GTK_WINDOW(win), title ? title : tr("PI 扩展"));
    gtk_window_set_default_size(GTK_WINDOW(win), width, height);
    g_signal_connect(win, "close-request",
                     G_CALLBACK(on_dialog_close_request), ctx);
    /* Attach ctx to window; freed when window is destroyed. */
    g_object_weak_ref(G_OBJECT(win), on_destroy_notify, ctx);
    ctx->window = GTK_WINDOW(win);
    g_ptr_array_add(ui->dialogs, ctx);
    return ctx->window;
}

static DialogCtx *create_dialog_ctx(ExtensionUi *ui, JsonObject *record)
{
    DialogCtx *ctx = g_new0(DialogCtx, 1);
    ctx->ui = ui;
    const char *id = pi_json_obj_get_string(record, "id");
    const char *method = pi_json_obj_get_string(record, "method");
    ctx->id = g_strdup(id ? id : "");
    ctx->method = g_strdup(method ? method : "");
    return ctx;
}

static void handle_select(ExtensionUi *ui, JsonObject *record)
{
    DialogCtx *ctx = create_dialog_ctx(ui, record);
    const char *title = pi_json_obj_get_string(record, "title");
    GtkWindow *win = create_dialog_window(ui, ctx, title, 420, -1);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(box, 12);
    gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    gtk_box_append(GTK_BOX(box), make_label_wrapped(title));

    JsonNode *on = json_object_has_member(record, "options")
        ? json_object_get_member(record, "options") : NULL;
    if (on && JSON_NODE_TYPE(on) == JSON_NODE_ARRAY) {
        JsonArray *arr = json_node_get_array(on);
        guint n = json_array_get_length(arr);
        for (guint i = 0; i < n; i++) {
            JsonNode *item = json_array_get_element(arr, i);
            const char *opt = (item && JSON_NODE_TYPE(item) == JSON_NODE_VALUE &&
                               json_node_get_value_type(item) == G_TYPE_STRING)
                ? json_node_get_string(item) : NULL;
            if (!opt)
                continue;
            GtkWidget *btn = gtk_button_new_with_label(opt);
            g_object_set_data_full(G_OBJECT(btn), "ada-option",
                                   g_strdup(opt), g_free);
            g_signal_connect(btn, "clicked", G_CALLBACK(on_select_option), ctx);
            gtk_box_append(GTK_BOX(box), btn);
        }
    }
    add_cancel_button(box, ctx);
    gtk_window_set_child(win, box);
    gtk_window_present(win);
}

static void handle_confirm(ExtensionUi *ui, JsonObject *record)
{
    DialogCtx *ctx = create_dialog_ctx(ui, record);
    const char *title = pi_json_obj_get_string(record, "title");
    const char *message = pi_json_obj_get_string(record, "message");
    GtkWindow *win = create_dialog_window(ui, ctx, title, 420, -1);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(box, 12);
    gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    gtk_box_append(GTK_BOX(box), make_label_wrapped(title));
    if (message)
        gtk_box_append(GTK_BOX(box), make_label_wrapped(message));

    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *no = gtk_button_new_with_label(tr("否"));
    GtkWidget *yes = gtk_button_new_with_label(tr("是"));
    g_signal_connect(no, "clicked", G_CALLBACK(on_confirm_no), ctx);
    g_signal_connect(yes, "clicked", G_CALLBACK(on_confirm_yes), ctx);
    gtk_box_append(GTK_BOX(buttons), no);
    gtk_box_append(GTK_BOX(buttons), yes);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(win, box);
    gtk_window_present(win);
}

static void handle_text_dialog(ExtensionUi *ui, JsonObject *record,
                               gboolean multiline)
{
    DialogCtx *ctx = create_dialog_ctx(ui, record);
    const char *title = pi_json_obj_get_string(record, "title");
    const char *prefill = pi_json_obj_get_string(record,
                                                 multiline ? "prefill" : "placeholder");
    if (!multiline)
        prefill = NULL; /* placeholder is not content */
    GtkWindow *win = create_dialog_window(ui, ctx, title, 480, multiline ? 300 : -1);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(box, 12);
    gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    gtk_box_append(GTK_BOX(box), make_label_wrapped(title));

    GtkWidget *input = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(input), GTK_WRAP_WORD_CHAR);
    g_object_set_data(G_OBJECT(win), "ada-input", input);
    if (prefill) {
        GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(input));
        gtk_text_buffer_set_text(buf, prefill, -1);
    }
    if (multiline) {
        GtkWidget *scroll = gtk_scrolled_window_new();
        gtk_widget_set_vexpand(scroll, TRUE);
        gtk_widget_set_size_request(scroll, -1, 180);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), input);
        gtk_box_append(GTK_BOX(box), scroll);
    } else {
        gtk_widget_set_size_request(input, -1, 40);
        gtk_box_append(GTK_BOX(box), input);
    }

    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *ok = gtk_button_new_with_label(tr("确定"));
    g_signal_connect(ok, "clicked", G_CALLBACK(on_text_submit), ctx);
    GtkWidget *cancel = gtk_button_new_with_label(tr("取消"));
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_cancel_clicked), ctx);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), ok);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(win, box);
    gtk_window_present(win);
}

ExtensionUi *extension_ui_new(GtkWindow *parent, ExtensionUiSendFn send_fn,
                              gpointer send_ud, const ExtensionUiCallbacks *cbs,
                              gpointer cbs_ud)
{
    ExtensionUi *ui = g_new0(ExtensionUi, 1);
    ui->parent = parent;
    ui->send_fn = send_fn;
    ui->send_ud = send_ud;
    if (cbs)
        ui->cbs = *cbs;
    ui->cbs_ud = cbs_ud;
    ui->dialogs = g_ptr_array_new();
    return ui;
}

void extension_ui_cancel_all(ExtensionUi *ui)
{
    if (!ui || !ui->dialogs)
        return;
    while (ui->dialogs->len > 0) {
        DialogCtx *ctx = g_ptr_array_index(ui->dialogs, ui->dialogs->len - 1);
        g_ptr_array_remove_index(ui->dialogs, ui->dialogs->len - 1);
        if (!ctx->replied) {
            JsonObject *payload = json_object_new();
            json_object_set_boolean_member(payload, "cancelled", TRUE);
            send_response(ctx, payload);
            json_object_unref(payload);
        }
        GtkWindow *win = ctx->window;
        ctx->window = NULL;
        if (win)
            gtk_window_destroy(win);
    }
}

void extension_ui_destroy(ExtensionUi *ui)
{
    if (!ui)
        return;
    extension_ui_cancel_all(ui);
    if (ui->dialogs)
        g_ptr_array_free(ui->dialogs, TRUE);
    g_free(ui);
}

void extension_ui_handle_request(ExtensionUi *ui, JsonObject *record)
{
    if (!ui || !record)
        return;
    const char *method = pi_json_obj_get_string(record, "method");
    if (!method)
        return;

    if (g_strcmp0(method, "notify") == 0) {
        const char *msg = pi_json_obj_get_string(record, "message");
        const char *ntype = pi_json_obj_get_string(record, "notifyType");
        if (ui->cbs.on_notify)
            ui->cbs.on_notify(msg, ntype, ui->cbs_ud);
        return;
    }
    if (g_strcmp0(method, "setTitle") == 0) {
        const char *title = pi_json_obj_get_string(record, "title");
        if (ui->cbs.on_set_title)
            ui->cbs.on_set_title(title, ui->cbs_ud);
        return;
    }
    if (g_strcmp0(method, "set_editor_text") == 0) {
        const char *text = pi_json_obj_get_string(record, "text");
        if (ui->cbs.on_set_editor_text)
            ui->cbs.on_set_editor_text(text, ui->cbs_ud);
        return;
    }
    if (g_strcmp0(method, "setStatus") == 0) {
        const char *key = pi_json_obj_get_string(record, "statusKey");
        const char *text = pi_json_obj_get_string(record, "statusText");
        if (ui->cbs.on_set_status)
            ui->cbs.on_set_status(key, text, ui->cbs_ud);
        return;
    }
    if (g_strcmp0(method, "setWidget") == 0)
        return; /* not rendered in v1 */

    /* Dialog methods: select / confirm / input / editor */
    const char *id = pi_json_obj_get_string(record, "id");
    if (!id) {
        g_warning("extension_ui_request without id for method %s", method);
        return;
    }
    if (g_strcmp0(method, "select") == 0) {
        handle_select(ui, record);
    } else if (g_strcmp0(method, "confirm") == 0) {
        handle_confirm(ui, record);
    } else if (g_strcmp0(method, "input") == 0) {
        handle_text_dialog(ui, record, FALSE);
    } else if (g_strcmp0(method, "editor") == 0) {
        handle_text_dialog(ui, record, TRUE);
    } else {
        /* Unknown dialog method: cancel so PI is not blocked. */
        JsonObject *payload = json_object_new();
        json_object_set_boolean_member(payload, "cancelled", TRUE);
        if (ui->send_fn)
            ui->send_fn(id, payload, ui->send_ud);
        json_object_unref(payload);
    }
}
