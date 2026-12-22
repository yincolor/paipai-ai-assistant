#ifndef UI_BASH_PANEL_H
#define UI_BASH_PANEL_H

#include <gtk/gtk.h>
#include <json-glib/json-glib.h>

typedef struct BashPanel BashPanel;

/* Send a bash command. Returns the generated request id (newly allocated;
 * caller owns) used to correlate streamed bash_execution_update events, or
 * NULL if the command could not be sent. */
typedef char *(*BashPanelSendFn)(const char *command,
                                 gboolean exclude_from_context,
                                 gpointer user_data);

/* Abort the currently running bash command. */
typedef void (*BashPanelAbortFn)(gpointer user_data);

BashPanel *bash_panel_new(BashPanelSendFn send_fn, BashPanelAbortFn abort_fn,
                          gpointer user_data);

/* Root widget (owned by the panel; append to a container). */
GtkWidget *bash_panel_widget(BashPanel *panel);

/* Free panel bookkeeping. The widget must already be unparented or will be
 * destroyed with its window. Safe to call with NULL. */
void bash_panel_destroy(BashPanel *panel);

/* Route a bash_execution_update event (id + delta). */
void bash_panel_handle_update(BashPanel *panel, const char *id,
                              const char *delta);

/* Route the final response of the bash command. `id` may be NULL to mean the
 * currently running command. */
void bash_panel_handle_response(BashPanel *panel, const char *id,
                                gboolean success, const char *error,
                                JsonNode *data);

/* Clear running state (e.g. after the PI client stops/exits). */
void bash_panel_reset(BashPanel *panel);

#endif /* UI_BASH_PANEL_H */
