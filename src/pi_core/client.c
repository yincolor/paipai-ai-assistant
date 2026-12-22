#include "pi_core/client.h"

#include <string.h>

struct PiClient {
    PiClientOptions opts;
    PiClientCallbacks cbs;
    gpointer user_data;

    PiProcess *process;
    PiFramer framer;
    PiProtocol *protocol;
    PiSessionState *state;

    GString *stderr_log;
    gsize max_stderr_log;
    gboolean started;
};

static char **build_default_argv(void)
{
    char **argv = g_new0(char *, 3);
    argv[0] = g_strdup("pi");
    argv[1] = g_strdup("--mode");
    argv[2] = g_strdup("rpc");
    return argv;
}

static void free_argv(char **argv)
{
    if (!argv)
        return;
    for (char **p = argv; *p; p++)
        g_free(*p);
    g_free(argv);
}

static gboolean client_write(const char *data, size_t len, gpointer user_data)
{
    PiClient *c = user_data;
    if (!c->process)
        return FALSE;
    return pi_process_write(c->process, data, len);
}

static void client_on_frame(const char *line, size_t len, gpointer user_data)
{
    PiProtocol *protocol = user_data;
    pi_protocol_handle_line(protocol, line, len);
}

static void client_on_stdout(const char *data, size_t len, gpointer user_data)
{
    PiClient *c = user_data;
    GError *err = NULL;
    if (!pi_framer_push(&c->framer, data, len, client_on_frame,
                        c->protocol, &err)) {
        g_warning("pi client: framing error: %s", err ? err->message : "unknown");
        g_clear_error(&err);
    }
}

static void client_on_stderr(const char *data, size_t len, gpointer user_data)
{
    PiClient *c = user_data;
    if (!c->stderr_log)
        return;
    g_string_append_len(c->stderr_log, data, (gssize)len);
    if (c->max_stderr_log > 0 && c->stderr_log->len > c->max_stderr_log) {
        gsize excess = c->stderr_log->len - c->max_stderr_log;
        g_string_erase(c->stderr_log, 0, (gssize)excess);
    }
}

static void client_on_exit(gboolean normal, int exit_code, int signal_num,
                           gpointer user_data)
{
    PiClient *c = user_data;
    if (c->cbs.on_exit)
        c->cbs.on_exit(normal, exit_code, signal_num, c->user_data);
}

static void client_on_event(JsonObject *record, gpointer user_data)
{
    PiClient *c = user_data;
    pi_session_state_handle_event(c->state, record);
    if (c->cbs.on_event)
        c->cbs.on_event(record, c->user_data);
}

PiClient *pi_client_new(const PiClientOptions *opts,
                        const PiClientCallbacks *callbacks,
                        gpointer user_data)
{
    PiClient *c = g_new0(PiClient, 1);
    if (opts)
        c->opts = *opts;
    else
        memset(&c->opts, 0, sizeof(c->opts));
    if (callbacks)
        c->cbs = *callbacks;
    c->user_data = user_data;
    c->max_stderr_log = c->opts.max_stderr_log ? c->opts.max_stderr_log : 64 * 1024;
    c->stderr_log = g_string_new(NULL);
    pi_framer_init(&c->framer, c->opts.max_frame ? c->opts.max_frame
                                                 : PI_FRAME_DEFAULT_MAX);
    c->protocol = pi_protocol_new(client_write, c);
    pi_protocol_set_event_cb(c->protocol, client_on_event, c);
    c->state = pi_session_state_new();
    return c;
}

gboolean pi_client_start(PiClient *c, GError **error)
{
    g_return_val_if_fail(c != NULL, FALSE);
    if (c->started)
        return TRUE;

    char **owned_argv = NULL;
    char **argv = c->opts.argv;
    if (!argv) {
        owned_argv = build_default_argv();
        argv = owned_argv;
    }

    PiProcessOptions popts;
    memset(&popts, 0, sizeof(popts));
    popts.cwd = c->opts.cwd;
    popts.argv = argv;
    popts.envp = c->opts.envp;
    popts.max_write_queue = c->opts.max_write_queue;
    popts.new_process_group = c->opts.new_process_group;

    PiProcessCallbacks pcbs;
    memset(&pcbs, 0, sizeof(pcbs));
    pcbs.on_stdout = client_on_stdout;
    pcbs.on_stderr = client_on_stderr;
    pcbs.on_exit = client_on_exit;

    c->process = pi_process_start(&popts, &pcbs, c, error);
    free_argv(owned_argv);
    if (!c->process)
        return FALSE;
    c->started = TRUE;
    return TRUE;
}

void pi_client_shutdown(PiClient *c, guint grace_ms)
{
    if (c && c->process)
        pi_process_shutdown(c->process, grace_ms);
}

void pi_client_kill(PiClient *c)
{
    if (c && c->process)
        pi_process_kill(c->process);
}

void pi_client_free(PiClient *c)
{
    if (!c)
        return;
    if (c->process) {
        pi_process_free(c->process);
        c->process = NULL;
    }
    if (c->protocol) {
        pi_protocol_free(c->protocol);
        c->protocol = NULL;
    }
    if (c->state) {
        pi_session_state_free(c->state);
        c->state = NULL;
    }
    pi_framer_clear(&c->framer);
    if (c->stderr_log)
        g_string_free(c->stderr_log, TRUE);
    g_free(c);
}

PiSessionState *pi_client_state(PiClient *c)
{
    return c ? c->state : NULL;
}

PiProtocol *pi_client_protocol(PiClient *c)
{
    return c ? c->protocol : NULL;
}

gboolean pi_client_request(PiClient *c, const char *type, JsonObject *payload,
                           guint timeout_ms, PiResponseCb cb, gpointer user_data,
                           GDestroyNotify user_data_destroy)
{
    return pi_client_request_id(c, type, payload, timeout_ms, cb, user_data,
                                user_data_destroy, NULL);
}

gboolean pi_client_request_id(PiClient *c, const char *type, JsonObject *payload,
                              guint timeout_ms, PiResponseCb cb,
                              gpointer user_data, GDestroyNotify user_data_destroy,
                              char **out_id)
{
    if (!c || !c->protocol)
        return FALSE;
    return pi_protocol_request_id(c->protocol, type, payload, timeout_ms, cb,
                                  user_data, user_data_destroy, out_id);
}

gboolean pi_client_send_raw(PiClient *c, JsonObject *payload,
                            const char *id, const char *type)
{
    if (!c || !c->protocol)
        return FALSE;
    return pi_protocol_send_raw(c->protocol, payload, id, type);
}

gboolean pi_client_prompt(PiClient *c, const char *message, guint timeout_ms,
                          PiResponseCb cb, gpointer ud, GDestroyNotify destroy)
{
    JsonObject *p = json_object_new();
    json_object_set_string_member(p, "message", message ? message : "");
    gboolean ok = pi_client_request(c, "prompt", p, timeout_ms, cb, ud, destroy);
    json_object_unref(p);
    return ok;
}

gboolean pi_client_abort(PiClient *c, guint timeout_ms,
                         PiResponseCb cb, gpointer ud, GDestroyNotify destroy)
{
    return pi_client_request(c, "abort", NULL, timeout_ms, cb, ud, destroy);
}

gboolean pi_client_get_state(PiClient *c, guint timeout_ms,
                             PiResponseCb cb, gpointer ud, GDestroyNotify destroy)
{
    return pi_client_request(c, "get_state", NULL, timeout_ms, cb, ud, destroy);
}

gboolean pi_client_bash(PiClient *c, const char *command,
                        gboolean exclude_from_context, guint timeout_ms,
                        PiResponseCb cb, gpointer ud, GDestroyNotify destroy,
                        char **out_id)
{
    JsonObject *p = json_object_new();
    json_object_set_string_member(p, "command", command ? command : "");
    if (exclude_from_context)
        json_object_set_boolean_member(p, "excludeFromContext", TRUE);
    gboolean ok = pi_client_request_id(c, "bash", p, timeout_ms, cb, ud,
                                       destroy, out_id);
    json_object_unref(p);
    return ok;
}

gboolean pi_client_abort_bash(PiClient *c, guint timeout_ms,
                              PiResponseCb cb, gpointer ud,
                              GDestroyNotify destroy)
{
    return pi_client_request(c, "abort_bash", NULL, timeout_ms, cb, ud, destroy);
}

gboolean pi_client_is_running(PiClient *c)
{
    return c && c->process && pi_process_is_running(c->process);
}

gsize pi_client_pending_write(PiClient *c)
{
    return c && c->process ? pi_process_pending_write(c->process) : 0;
}

gsize pi_client_max_write_queue(PiClient *c)
{
    return c && c->process ? pi_process_max_write_queue(c->process) : 0;
}

const char *pi_client_stderr_log(PiClient *c)
{
    return c && c->stderr_log ? c->stderr_log->str : NULL;
}

gsize pi_client_stderr_log_len(PiClient *c)
{
    return c && c->stderr_log ? c->stderr_log->len : 0;
}
