#ifndef PI_PROTOCOL_H
#define PI_PROTOCOL_H

#include <glib.h>
#include <json-glib/json-glib.h>

typedef struct PiProtocol PiProtocol;

/* Write one complete JSONL frame (including '\n'). Should copy data and return
 * TRUE when accepted into the output queue. */
typedef gboolean (*PiWriteFn)(const char *data, size_t len, gpointer user_data);

/* Response callback. `data` is borrowed and valid only during the callback.
 * `error` is NULL on success. */
typedef void (*PiResponseCb)(gboolean success, const char *command, const char *error,
                             JsonNode *data, gpointer user_data);

/* Every non-response protocol record (session events, extension_ui_request,
 * extension_error, ...). `record` is borrowed during the callback. */
typedef void (*PiEventCb)(JsonObject *record, gpointer user_data);

PiProtocol *pi_protocol_new(PiWriteFn write_fn, gpointer write_user_data);
void pi_protocol_free(PiProtocol *p);

void pi_protocol_set_event_cb(PiProtocol *p, PiEventCb cb, gpointer user_data);

/* Send a command with a generated unique id and register a pending entry.
 * payload members are copied; "id"/"type" in payload are ignored.
 * timeout_ms == 0 means no response deadline.
 * Returns FALSE if the write was rejected (callback will not be invoked). */
gboolean pi_protocol_request(PiProtocol *p, const char *type, JsonObject *payload,
                             guint timeout_ms, PiResponseCb cb, gpointer user_data,
                             GDestroyNotify user_data_destroy);

/* Like pi_protocol_request(), but also stores a copy of the generated request
 * id in *out_id (caller frees with g_free) when out_id is non-NULL. This is
 * needed to correlate streamed events that echo the command id (e.g.
 * bash_execution_update). */
gboolean pi_protocol_request_id(PiProtocol *p, const char *type,
                                JsonObject *payload, guint timeout_ms,
                                PiResponseCb cb, gpointer user_data,
                                GDestroyNotify user_data_destroy,
                                char **out_id);

/* Send a command without expecting a response (e.g. extension_ui_response). */
gboolean pi_protocol_send_raw(PiProtocol *p, JsonObject *payload,
                              const char *id, const char *type);

/* Feed one JSONL record (without trailing newline). */
void pi_protocol_handle_line(PiProtocol *p, const char *line, size_t len);

guint pi_protocol_pending_count(PiProtocol *p);

#endif
