#include "pi_core/protocol.h"

#include "pi_core/json_util.h"
#include <string.h>

typedef struct {
    GString *out;
    GPtrArray *frames;
} FakeWriter;

static gboolean write_cb(const char *data, size_t len, gpointer user_data)
{
    FakeWriter *w = user_data;
    g_string_append_len(w->out, data, (gssize)len);
    g_ptr_array_add(w->frames, g_strndup(data, len));
    return TRUE;
}

static void write_init(FakeWriter *w)
{
    w->out = g_string_new(NULL);
    w->frames = g_ptr_array_new_with_free_func(g_free);
}
static void write_clear(FakeWriter *w)
{
    g_string_free(w->out, TRUE);
    g_ptr_array_free(w->frames, TRUE);
}

static const char *frame_at(FakeWriter *w, guint i)
{
    return g_ptr_array_index(w->frames, i);
}

static char *extract_id(const char *frame)
{
    JsonParser *p = json_parser_new();
    g_assert_true(json_parser_load_from_data(p, frame, -1, NULL));
    JsonObject *o = json_node_get_object(json_parser_get_root(p));
    char *id = g_strdup(pi_json_obj_get_string(o, "id"));
    g_object_unref(p);
    return id;
}

typedef struct {
    gboolean called;
    gboolean success;
    char *command;
    char *error;
    char *data_text;
} RespResult;

static void resp_cb(gboolean success, const char *command, const char *error,
                    JsonNode *data, gpointer user_data)
{
    RespResult *r = user_data;
    g_assert_false(r->called);
    r->called = TRUE;
    r->success = success;
    r->command = g_strdup(command);
    r->error = g_strdup(error);
    if (data)
        r->data_text = json_to_string(data, FALSE);
}

static void resp_result_clear(RespResult *r)
{
    g_free(r->command);
    g_free(r->error);
    g_free(r->data_text);
}

static gboolean *g_destroy_marker = NULL;

static void destroy_marker(gpointer user_data)
{
    (void)user_data;
    if (g_destroy_marker)
        *g_destroy_marker = TRUE;
}

static void test_request_response(void)
{
    FakeWriter w;
    write_init(&w);
    PiProtocol *p = pi_protocol_new(write_cb, &w);

    JsonObject *payload = json_object_new();
    json_object_set_string_member(payload, "message", "hi\n\"there\"");
    json_object_set_string_member(payload, "id", "attacker-id");
    json_object_set_string_member(payload, "type", "evil");

    RespResult r = {0};
    gboolean destroyed = FALSE;
    g_destroy_marker = &destroyed;
    g_assert_true(pi_protocol_request(p, "prompt", payload, 0, resp_cb, &r,
                                      destroy_marker));
    json_object_unref(payload);

    g_assert_cmpuint(w.frames->len, ==, 1);
    const char *frame = frame_at(&w, 0);
    g_assert_nonnull(strstr(frame, "\"type\":\"prompt\""));
    g_assert_nonnull(strstr(frame, "hi\\n\\\"there\\\""));
    g_assert_null(strstr(frame, "attacker-id"));
    g_assert_nonnull(strchr(frame, '\n'));
    g_assert_cmpuint(pi_protocol_pending_count(p), ==, 1);
    g_assert_false(destroyed);

    char *id = extract_id(frame);
    g_assert_cmpstr(id, ==, "req-1");
    char *resp = g_strdup_printf(
        "{\"id\":\"%s\",\"type\":\"response\",\"command\":\"prompt\","
        "\"success\":true,\"data\":{\"disposition\":\"started\"}}", id);
    pi_protocol_handle_line(p, resp, strlen(resp));
    g_free(resp);
    g_free(id);

    g_assert_true(r.called);
    g_assert_true(r.success);
    g_assert_null(r.error);
    g_assert_cmpstr(r.command, ==, "prompt");
    g_assert_nonnull(strstr(r.data_text, "started"));
    g_assert_true(destroyed);
    g_assert_cmpuint(pi_protocol_pending_count(p), ==, 0);
    resp_result_clear(&r);
    g_destroy_marker = NULL;
    pi_protocol_free(p);
    write_clear(&w);
}

static void test_out_of_order_and_error(void)
{
    FakeWriter w;
    write_init(&w);
    PiProtocol *p = pi_protocol_new(write_cb, &w);

    RespResult r1 = {0}, r2 = {0}, r3 = {0};
    g_assert_true(pi_protocol_request(p, "prompt", NULL, 0, resp_cb, &r1, NULL));
    g_assert_true(pi_protocol_request(p, "get_state", NULL, 0, resp_cb, &r2, NULL));
    g_assert_true(pi_protocol_request(p, "set_model", NULL, 0, resp_cb, &r3, NULL));
    g_assert_cmpuint(w.frames->len, ==, 3);

    char *id1 = extract_id(frame_at(&w, 0));
    char *id2 = extract_id(frame_at(&w, 1));
    char *id3 = extract_id(frame_at(&w, 2));
    g_assert_cmpstr(id1, ==, "req-1");
    g_assert_cmpstr(id2, ==, "req-2");
    g_assert_cmpstr(id3, ==, "req-3");

    /* Respond out of order: 3rd request first, then 2nd, then 1st with error. */
    char *resp3 = g_strdup_printf(
        "{\"id\":\"%s\",\"type\":\"response\",\"command\":\"set_model\","
        "\"success\":true,\"data\":{\"id\":\"m\"}}", id3);
    pi_protocol_handle_line(p, resp3, strlen(resp3));
    g_free(resp3);
    g_assert_true(r3.called && r3.success);
    g_assert_false(r1.called || r2.called);
    g_assert_cmpuint(pi_protocol_pending_count(p), ==, 2);

    char *resp2 = g_strdup_printf(
        "{\"id\":\"%s\",\"type\":\"response\",\"command\":\"get_state\","
        "\"success\":true,\"data\":{}}", id2);
    pi_protocol_handle_line(p, resp2, strlen(resp2));
    g_free(resp2);
    g_assert_true(r2.called && r2.success);

    char *resp1 = g_strdup_printf(
        "{\"id\":\"%s\",\"type\":\"response\",\"command\":\"prompt\","
        "\"success\":false,\"error\":\"Agent is already streaming\"}", id1);
    pi_protocol_handle_line(p, resp1, strlen(resp1));
    g_free(resp1);
    g_assert_true(r1.called);
    g_assert_false(r1.success);
    g_assert_cmpstr(r1.error, ==, "Agent is already streaming");
    g_assert_cmpuint(pi_protocol_pending_count(p), ==, 0);

    resp_result_clear(&r1);
    resp_result_clear(&r2);
    resp_result_clear(&r3);
    g_free(id1);
    g_free(id2);
    g_free(id3);
    pi_protocol_free(p);
    write_clear(&w);
}

typedef struct {
    RespResult r;
    gboolean destroy_called;
} TimeoutCtx;

static void timeout_cb(gboolean success, const char *command, const char *error,
                       JsonNode *data, gpointer user_data)
{
    TimeoutCtx *ctx = user_data;
    g_assert_false(ctx->r.called);
    ctx->r.called = TRUE;
    ctx->r.success = success;
    ctx->r.command = g_strdup(command);
    ctx->r.error = g_strdup(error);
    (void)data;
}

static void timeout_destroy(gpointer user_data)
{
    TimeoutCtx *ctx = user_data;
    ctx->destroy_called = TRUE;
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

static gboolean timeout_done(gpointer ud)
{
    TimeoutCtx *ctx = ud;
    return ctx->r.called;
}

static void test_timeout(void)
{
    FakeWriter w;
    write_init(&w);
    PiProtocol *p = pi_protocol_new(write_cb, &w);
    TimeoutCtx ctx = {0};
    g_assert_true(pi_protocol_request(p, "get_state", NULL, 30, timeout_cb, &ctx,
                                      timeout_destroy));
    pump_until(timeout_done, &ctx, 1000);
    g_assert_true(ctx.r.called);
    g_assert_false(ctx.r.success);
    g_assert_cmpstr(ctx.r.error, ==, "command timed out");
    g_assert_true(ctx.destroy_called);
    g_assert_cmpuint(pi_protocol_pending_count(p), ==, 0);
    resp_result_clear(&ctx.r);
    pi_protocol_free(p);
    write_clear(&w);
}

static void test_free_with_pending(void)
{
    FakeWriter w;
    write_init(&w);
    PiProtocol *p = pi_protocol_new(write_cb, &w);
    TimeoutCtx ctx = {0};
    g_assert_true(pi_protocol_request(p, "get_state", NULL, 60000, timeout_cb, &ctx,
                                      timeout_destroy));
    pi_protocol_free(p); /* must cancel timer, call destroy, skip callback */
    g_assert_false(ctx.r.called);
    g_assert_true(ctx.destroy_called);
    write_clear(&w);
}

static int g_event_count = 0;
static void count_event(JsonObject *obj, gpointer user_data)
{
    (void)obj;
    (void)user_data;
    g_event_count++;
}

static void test_events(void)
{
    FakeWriter w;
    write_init(&w);
    PiProtocol *p = pi_protocol_new(write_cb, &w);
    pi_protocol_set_event_cb(p, count_event, NULL);
    g_event_count = 0;

    const char *ev = "{\"type\":\"agent_start\"}";
    pi_protocol_handle_line(p, ev, strlen(ev));
    const char *ui =
        "{\"type\":\"extension_ui_request\",\"id\":\"u1\",\"method\":\"confirm\"}";
    pi_protocol_handle_line(p, ui, strlen(ui));
    g_assert_cmpint(g_event_count, ==, 2);

    /* Malformed, non-object, missing type, and unmatched response must not crash. */
    pi_protocol_handle_line(p, "{bad", 4);
    pi_protocol_handle_line(p, "[]", 2);
    pi_protocol_handle_line(p, "{\"x\":1}", 7);
    const char *unmatched =
        "{\"type\":\"response\",\"id\":\"nope\",\"success\":true}";
    pi_protocol_handle_line(p, unmatched, strlen(unmatched));
    g_assert_cmpint(g_event_count, ==, 2);

    pi_protocol_free(p);
    write_clear(&w);
}

static void test_request_id_out(void)
{
    FakeWriter w;
    write_init(&w);
    PiProtocol *p = pi_protocol_new(write_cb, &w);

    char *out_id = NULL;
    g_assert_true(pi_protocol_request_id(p, "bash", NULL, 0, NULL, NULL,
                                         NULL, &out_id));
    g_assert_nonnull(out_id);
    char *frame_id = extract_id(frame_at(&w, 0));
    g_assert_cmpstr(out_id, ==, frame_id);
    g_free(out_id);
    g_free(frame_id);
    pi_protocol_free(p);
    write_clear(&w);
}

int main(void)
{
    test_request_response();
    test_out_of_order_and_error();
    test_timeout();
    test_free_with_pending();
    test_events();
    test_request_id_out();
    g_print("test_protocol: OK\n");
    return 0;
}
