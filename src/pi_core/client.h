#ifndef PI_CLIENT_H
#define PI_CLIENT_H

#include <glib.h>
#include <json-glib/json-glib.h>

#include "pi_core/framing.h"
#include "pi_core/process.h"
#include "pi_core/protocol.h"
#include "pi_core/session_state.h"

typedef struct PiClient PiClient;

typedef struct {
    const char *cwd;          /* optional */
    char **argv;              /* optional; NULL => {"pi","--mode","rpc"} */
    char **envp;              /* optional */
    size_t max_frame;         /* 0 => default 64 MiB */
    gsize max_write_queue;    /* 0 => 1 MiB */
    gboolean new_process_group;
    gsize max_stderr_log;     /* 0 => 64 KiB */
} PiClientOptions;

typedef struct {
    void (*on_event)(JsonObject *record, gpointer user_data);
    void (*on_exit)(gboolean normal, int exit_code, int signal_num, gpointer user_data);
} PiClientCallbacks;

PiClient *pi_client_new(const PiClientOptions *opts,
                        const PiClientCallbacks *callbacks,
                        gpointer user_data);

gboolean pi_client_start(PiClient *c, GError **error);
void pi_client_shutdown(PiClient *c, guint grace_ms);
void pi_client_kill(PiClient *c);
void pi_client_free(PiClient *c);

PiSessionState *pi_client_state(PiClient *c);
PiProtocol *pi_client_protocol(PiClient *c);

/* Send a queued command. Returns FALSE if the write queue is full / closed.
 * `payload` may be NULL. */
gboolean pi_client_request(PiClient *c, const char *type, JsonObject *payload,
                           guint timeout_ms, PiResponseCb cb, gpointer user_data,
                           GDestroyNotify user_data_destroy);

gboolean pi_client_send_raw(PiClient *c, JsonObject *payload,
                            const char *id, const char *type);

/* Convenience wrappers; the caller owns payload if non-NULL (unreffed here). */
gboolean pi_client_prompt(PiClient *c, const char *message, guint timeout_ms,
                          PiResponseCb cb, gpointer ud, GDestroyNotify destroy);
gboolean pi_client_abort(PiClient *c, guint timeout_ms,
                         PiResponseCb cb, gpointer ud, GDestroyNotify destroy);
gboolean pi_client_get_state(PiClient *c, guint timeout_ms,
                             PiResponseCb cb, gpointer ud, GDestroyNotify destroy);

gboolean pi_client_is_running(PiClient *c);
gsize pi_client_pending_write(PiClient *c);
gsize pi_client_max_write_queue(PiClient *c);

/* Bounded stderr ring log (never parsed as protocol). */
const char *pi_client_stderr_log(PiClient *c);
gsize pi_client_stderr_log_len(PiClient *c);

#endif
