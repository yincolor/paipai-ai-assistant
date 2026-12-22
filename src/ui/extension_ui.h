#ifndef UI_EXTENSION_UI_H
#define UI_EXTENSION_UI_H

#include <gtk/gtk.h>
#include <json-glib/json-glib.h>

typedef struct ExtensionUi ExtensionUi;

/* Send an extension_ui_response with the given id and payload fields. */
typedef void (*ExtensionUiSendFn)(const char *id, JsonObject *payload,
                                  gpointer user_data);

typedef struct {
    void (*on_notify)(const char *message, const char *notify_type, gpointer user_data);
    void (*on_set_title)(const char *title, gpointer user_data);
    void (*on_set_editor_text)(const char *text, gpointer user_data);
    void (*on_set_status)(const char *key, const char *text, gpointer user_data);
    void (*on_dialog_reply)(const char *method, const char *value, gboolean cancelled,
                            gpointer user_data);
} ExtensionUiCallbacks;

ExtensionUi *extension_ui_new(GtkWindow *parent, ExtensionUiSendFn send_fn,
                              gpointer send_ud, const ExtensionUiCallbacks *cbs,
                              gpointer cbs_ud);
void extension_ui_destroy(ExtensionUi *ui);

/* Handle one extension_ui_request record (any method). */
void extension_ui_handle_request(ExtensionUi *ui, JsonObject *record);

/* Close all open dialogs, replying cancelled:true for each. */
void extension_ui_cancel_all(ExtensionUi *ui);

#endif
