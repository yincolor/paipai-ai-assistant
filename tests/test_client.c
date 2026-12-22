#include "pi_core/client.h"

#include "pi_core/json_util.h"
#include <string.h>

typedef struct {
    PiClient *client;
    int event_count;
    gboolean exited;
    gboolean exit_normal;
    int exit_code;
    int exit_signal;
    gboolean saw_ext_request;
    gboolean auto_reply_ext;
    gboolean saw_prompt_response;
    GString *bash_deltas;
    char *bash_update_id;
} App;

typedef struct {
    gboolean called;
    gboolean success;
    char *error;
    char *data_text;
} Resp;

static void resp_clear(Resp *r)
{
    g_free(r->error);
    g_free(r->data_text);
    memset(r, 0, sizeof(*r));
}

static void simple_resp_cb(gboolean success, const char *command, const char *error,
                           JsonNode *data, gpointer user_data)
{
    (void)command;
    Resp *r = user_data;
    g_assert_false(r->called);
    r->called = TRUE;
    r->success = success;
    r->error = g_strdup(error);
    if (data)
        r->data_text = json_to_string(data, FALSE);
}

static PiClient *g_state_client = NULL;

static void state_cb(gboolean success, const char *command, const char *error,
                     JsonNode *data, gpointer user_data)
{
    Resp *r = user_data;
    (void)command;
    g_assert_false(r->called);
    r->called = TRUE;
    r->success = success;
    r->error = g_strdup(error);
    if (data)
        r->data_text = json_to_string(data, FALSE);
    if (success && data && g_state_client)
        pi_session_state_update_state_data(pi_client_state(g_state_client), data);
}

static void app_on_event(JsonObject *record, gpointer user_data)
{
    App *app = user_data;
    app->event_count++;
    const char *type = pi_json_obj_get_string(record, "type");
    if (g_strcmp0(type, "agent_start") == 0)
        app->saw_prompt_response = TRUE;
    if (g_strcmp0(type, "bash_execution_update") == 0) {
        const char *delta = pi_json_obj_get_string(record, "delta");
        const char *id = pi_json_obj_get_string(record, "id");
        if (!app->bash_deltas)
            app->bash_deltas = g_string_new(NULL);
        if (delta)
            g_string_append(app->bash_deltas, delta);
        g_free(app->bash_update_id);
        app->bash_update_id = g_strdup(id);
    }
    if (g_strcmp0(type, "extension_ui_request") == 0) {
        app->saw_ext_request = TRUE;
        if (app->auto_reply_ext) {
            const char *id = pi_json_obj_get_string(record, "id");
            JsonObject *payload = json_object_new();
            json_object_set_string_member(payload, "value", "Allow");
            g_assert_true(pi_client_send_raw(app->client, payload, id,
                                             "extension_ui_response"));
            json_object_unref(payload);
        }
    }
}

static void app_on_exit(gboolean normal, int exit_code, int signal_num,
                        gpointer user_data)
{
    App *app = user_data;
    app->exited = TRUE;
    app->exit_normal = normal;
    app->exit_code = exit_code;
    app->exit_signal = signal_num;
}

static void pump_until(gboolean (*pred)(gpointer), gpointer ud, guint timeout_ms)
{
    gint64 deadline = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
    while (!pred(ud) && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {
        }
        g_usleep(2000);
    }
}

static gboolean resp_done(gpointer ud)
{
    Resp *r = ud;
    return r->called;
}

static gboolean bash_update_pred(gpointer ud)
{
    App *app = ud;
    return app->bash_deltas && app->bash_deltas->len > 0;
}

static gboolean exited_done(gpointer ud)
{
    App *app = ud;
    return app->exited;
}

typedef struct {
    PiClient *client;
    const char *text;
    gboolean aborted_required;
    gboolean aborted_value;
} SettledWait;

static gboolean settled_pred(gpointer ud)
{
    SettledWait *w = ud;
    PiSessionState *s = pi_client_state(w->client);
    if (pi_session_state_status(s) != PI_AGENT_SETTLED)
        return FALSE;
    if (w->aborted_required && pi_session_state_aborted(s) != w->aborted_value)
        return FALSE;
    if (w->text && g_strcmp0(pi_session_state_stream_text(s), w->text) != 0)
        return FALSE;
    return TRUE;
}

static gboolean running_pred(gpointer ud)
{
    PiClient *c = ud;
    PiSessionState *s = pi_client_state(c);
    return pi_session_state_status(s) == PI_AGENT_RUNNING &&
           g_strcmp0(pi_session_state_stream_text(s), "working...") == 0;
}

static gboolean name_pred(gpointer ud)
{
    SettledWait *w = ud;
    PiSessionState *s = pi_client_state(w->client);
    return pi_session_state_status(s) == PI_AGENT_SETTLED &&
           g_strcmp0(pi_session_state_session_name(s), w->text) == 0;
}

static PiClient *make_client(App *app, char **argv, guint stderr_delay_unused)
{
    (void)stderr_delay_unused;
    memset(app, 0, sizeof(*app));
    PiClientOptions opts;
    memset(&opts, 0, sizeof(opts));
    opts.argv = argv;
    opts.max_frame = 4 * 1024 * 1024;
    opts.max_write_queue = 1024 * 1024;
    PiClientCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.on_event = app_on_event;
    cbs.on_exit = app_on_exit;
    app->client = pi_client_new(&opts, &cbs, app);
    return app->client;
}

static void test_full_session(void)
{
    App app;
    char *argv[] = {PYTHON3, FAKE_PI_SCRIPT, "--stderr-bytes", "300000", NULL};
    PiClient *c = make_client(&app, argv, 0);
    GError *err = NULL;
    g_assert_true(pi_client_start(c, &err));
    g_assert_no_error(err);
    g_assert_true(pi_client_is_running(c));

    /* --- get_state handshake --- */
    Resp r = {0};
    g_state_client = c;
    g_assert_true(pi_client_request(c, "get_state", NULL, 1000, state_cb, &r, NULL));
    pump_until(resp_done, &r, 2000);
    g_assert_true(r.called && r.success);
    g_assert_cmpuint(pi_client_stderr_log_len(c), >, 0);
    g_assert_cmpuint(pi_client_stderr_log_len(c), <=, 64 * 1024);
    g_assert_cmpstr(pi_session_state_model_id(pi_client_state(c)), ==, "fake-model-a");
    g_assert_cmpstr(pi_session_state_session_file(pi_client_state(c)), ==,
                    "/tmp/fake-pi-session.jsonl");
    resp_clear(&r);

    /* --- normal prompt + streaming reconstruction --- */
    g_assert_true(pi_client_prompt(c, "hello", 1000, simple_resp_cb, &r, NULL));
    pump_until(resp_done, &r, 2000);
    g_assert_true(r.called && r.success);
    g_assert_nonnull(strstr(r.data_text, "started"));
    resp_clear(&r);
    SettledWait w = {c, "Hello from fake pi", FALSE, FALSE};
    pump_until(settled_pred, &w, 2000);
    g_assert_true(settled_pred(&w));
    g_assert_cmpstr(pi_session_state_status_name(pi_client_state(c)), ==, "settled");
    g_assert_false(pi_session_state_aborted(pi_client_state(c)));

    /* JSON escaping round trip with unicode and newline */
    g_assert_true(pi_client_prompt(c, "echo:\xe4\xbd\xa0\xe5\xa5\xbd\nworld", 1000,
                                   simple_resp_cb, &r, NULL));
    pump_until(resp_done, &r, 2000);
    resp_clear(&r);
    SettledWait w2 = {c, "\xe4\xbd\xa0\xe5\xa5\xbd\nworld", FALSE, FALSE};
    pump_until(settled_pred, &w2, 2000);
    g_assert_true(settled_pred(&w2));

    /* --- set_model uses provider + modelId --- */
    JsonObject *mp = json_object_new();
    json_object_set_string_member(mp, "provider", "fake2");
    json_object_set_string_member(mp, "modelId", "fake-model-b");
    g_assert_true(pi_client_request(c, "set_model", mp, 1000, simple_resp_cb, &r, NULL));
    json_object_unref(mp);
    pump_until(resp_done, &r, 2000);
    g_assert_true(r.called && r.success);
    g_assert_nonnull(strstr(r.data_text, "fake-model-b"));
    resp_clear(&r);

    JsonObject *bad = json_object_new();
    json_object_set_string_member(bad, "provider", "fake2");
    json_object_set_string_member(bad, "modelId", "missing");
    g_assert_true(pi_client_request(c, "set_model", bad, 1000, simple_resp_cb, &r, NULL));
    json_object_unref(bad);
    pump_until(resp_done, &r, 2000);
    g_assert_true(r.called && !r.success);
    g_assert_nonnull(strstr(r.error, "Model not found"));
    resp_clear(&r);

    /* --- phase 4 commands: thinking, auto toggles, stats, commands --- */
    g_assert_true(pi_client_request(c, "get_available_thinking_levels", NULL, 1000,
                                    simple_resp_cb, &r, NULL));
    pump_until(resp_done, &r, 2000);
    g_assert_true(r.called && r.success);
    g_assert_nonnull(strstr(r.data_text, "medium"));
    resp_clear(&r);

    JsonObject *tl = json_object_new();
    json_object_set_string_member(tl, "level", "high");
    g_assert_true(pi_client_request(c, "set_thinking_level", tl, 1000,
                                    simple_resp_cb, &r, NULL));
    json_object_unref(tl);
    pump_until(resp_done, &r, 2000);
    g_assert_true(r.called && r.success);
    resp_clear(&r);

    JsonObject *ac = json_object_new();
    json_object_set_boolean_member(ac, "enabled", FALSE);
    g_assert_true(pi_client_request(c, "set_auto_compaction", ac, 1000,
                                    simple_resp_cb, &r, NULL));
    json_object_unref(ac);
    pump_until(resp_done, &r, 2000);
    g_assert_true(r.called && r.success);
    resp_clear(&r);

    JsonObject *ar = json_object_new();
    json_object_set_boolean_member(ar, "enabled", FALSE);
    g_assert_true(pi_client_request(c, "set_auto_retry", ar, 1000,
                                    simple_resp_cb, &r, NULL));
    json_object_unref(ar);
    pump_until(resp_done, &r, 2000);
    g_assert_true(r.called && r.success);
    resp_clear(&r);

    g_assert_true(pi_client_request(c, "get_commands", NULL, 1000,
                                    simple_resp_cb, &r, NULL));
    pump_until(resp_done, &r, 2000);
    g_assert_true(r.called && r.success);
    g_assert_nonnull(strstr(r.data_text, "commands"));
    resp_clear(&r);

    g_assert_true(pi_client_request(c, "get_session_stats", NULL, 1000,
                                    simple_resp_cb, &r, NULL));
    pump_until(resp_done, &r, 2000);
    g_assert_true(r.called && r.success);
    g_assert_nonnull(strstr(r.data_text, "contextUsage"));
    resp_clear(&r);

    g_assert_true(pi_client_request(c, "new_session", NULL, 1000,
                                    simple_resp_cb, &r, NULL));
    pump_until(resp_done, &r, 2000);
    g_assert_true(r.called && r.success);
    resp_clear(&r);

    /* --- abortable prompt settles only after abort --- */
    g_assert_true(pi_client_prompt(c, "abortable", 1000, simple_resp_cb, &r, NULL));
    pump_until(resp_done, &r, 2000);
    resp_clear(&r);
    pump_until(running_pred, c, 2000);
    g_assert_true(running_pred(c));
    g_assert_true(pi_client_abort(c, 1000, simple_resp_cb, &r, NULL));
    pump_until(resp_done, &r, 2000);
    g_assert_true(r.called && r.success);
    resp_clear(&r);
    SettledWait wa = {c, NULL, TRUE, TRUE};
    pump_until(settled_pred, &wa, 2000);
    g_assert_true(settled_pred(&wa));

    /* --- tool execution events --- */
    g_assert_true(pi_client_prompt(c, "tool", 1000, simple_resp_cb, &r, NULL));
    pump_until(resp_done, &r, 2000);
    resp_clear(&r);
    SettledWait wt = {c, "done", FALSE, FALSE};
    pump_until(settled_pred, &wt, 2000);
    g_assert_true(settled_pred(&wt));
    g_assert_null(pi_session_state_last_error(pi_client_state(c)));

    /* --- extension dialog: reply from event callback --- */
    app.saw_ext_request = FALSE;
    app.auto_reply_ext = TRUE;
    g_assert_true(pi_client_prompt(c, "extdialog", 1000, simple_resp_cb, &r, NULL));
    pump_until(resp_done, &r, 2000);
    resp_clear(&r);
    SettledWait we = {c, "chosen:Allow", FALSE, FALSE};
    pump_until(name_pred, &we, 2000);
    g_assert_true(name_pred(&we));
    g_assert_true(app.saw_ext_request);

    /* --- bash command with streaming updates --- */
    char *bash_id = NULL;
    g_assert_true(pi_client_bash(c, "stream", FALSE, 1000, simple_resp_cb,
                                 &r, NULL, &bash_id));
    g_assert_nonnull(bash_id);
    pump_until(resp_done, &r, 2000);
    g_assert_true(r.called && r.success);
    g_assert_nonnull(strstr(r.data_text, "line1"));
    g_assert_nonnull(strstr(r.data_text, "line2"));
    g_assert_cmpstr(app.bash_update_id, ==, bash_id);
    g_assert_cmpstr(app.bash_deltas->str, ==, "line1\nline2\n");
    resp_clear(&r);
    g_free(bash_id);

    /* --- bash abort: hold command, then abort_bash --- */
    g_free(app.bash_update_id);
    app.bash_update_id = NULL;
    g_string_truncate(app.bash_deltas, 0);
    Resp rab = {0};
    char *bash_id2 = NULL;
    g_assert_true(pi_client_bash(c, "hold", TRUE, 1000, simple_resp_cb,
                                 &r, NULL, &bash_id2));
    g_assert_nonnull(bash_id2);
    pump_until(bash_update_pred, &app, 2000);
    g_assert_cmpstr(app.bash_deltas->str, ==, "working\n");
    g_assert_true(pi_client_abort_bash(c, 1000, simple_resp_cb, &rab, NULL));
    pump_until(resp_done, &rab, 2000);
    g_assert_true(rab.called && rab.success);
    pump_until(resp_done, &r, 2000);
    g_assert_true(r.called && r.success);
    g_assert_nonnull(strstr(r.data_text, "cancelled"));
    resp_clear(&rab);
    resp_clear(&r);
    g_free(bash_id2);

    /* --- crash: exit reported, stderr captured --- */
    g_assert_true(pi_client_prompt(c, "crash", 1000, simple_resp_cb, &r, NULL));
    pump_until(resp_done, &r, 2000);
    g_assert_true(r.called && r.success);
    resp_clear(&r);
    pump_until(exited_done, &app, 3000);
    g_assert_true(app.exited);
    g_assert_true(app.exit_normal);
    g_assert_cmpint(app.exit_code, ==, 3);
    g_assert_false(pi_client_is_running(c));
    g_assert_nonnull(strstr(pi_client_stderr_log(c), "fake pi crashing"));

    g_state_client = NULL;
    g_free(app.bash_update_id);
    if (app.bash_deltas)
        g_string_free(app.bash_deltas, TRUE);
    pi_client_free(c);
}

static void test_command_timeout(void)
{
    App app;
    char *argv[] = {PYTHON3, FAKE_PI_SCRIPT, "--delay-ms", "500", NULL};
    PiClient *c = make_client(&app, argv, 0);
    g_assert_true(pi_client_start(c, NULL));

    Resp r = {0};
    g_assert_true(pi_client_request(c, "get_state", NULL, 50, simple_resp_cb, &r, NULL));
    pump_until(resp_done, &r, 2000);
    g_assert_true(r.called);
    g_assert_false(r.success);
    g_assert_cmpstr(r.error, ==, "command timed out");
    resp_clear(&r);
    pi_client_free(c);
}

static void test_graceful_shutdown(void)
{
    App app;
    char *argv[] = {PYTHON3, FAKE_PI_SCRIPT, NULL};
    PiClient *c = make_client(&app, argv, 0);
    g_assert_true(pi_client_start(c, NULL));
    pi_client_shutdown(c, 2000);
    pump_until(exited_done, &app, 5000);
    g_assert_true(app.exited);
    g_assert_true(app.exit_normal);
    g_assert_cmpint(app.exit_code, ==, 0);
    pi_client_free(c);
}

static void test_exec_failure(void)
{
    App app;
    char *argv[] = {"definitely-not-a-real-pi-binary-xyz", NULL};
    PiClient *c = make_client(&app, argv, 0);
    GError *err = NULL;
    /* Exec failure is reported synchronously by pi_process_start. */
    g_assert_false(pi_client_start(c, &err));
    g_assert_nonnull(err);
    g_assert_nonnull(strstr(err->message, "definitely-not-a-real-pi-binary-xyz"));
    g_clear_error(&err);
    g_assert_false(pi_client_is_running(c));
    pi_client_free(c);
}

int main(void)
{
    test_full_session();
    test_command_timeout();
    test_graceful_shutdown();
    test_exec_failure();
    g_print("test_client: OK\n");
    return 0;
}
