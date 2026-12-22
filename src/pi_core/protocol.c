#include "pi_core/protocol.h"

#include "pi_core/json_util.h"

typedef struct {
    PiProtocol *proto;
    char *id;
    char *command;
    guint timeout_id;
    PiResponseCb cb;
    gpointer user_data;
    GDestroyNotify destroy;
} Pending;

struct PiProtocol {
    PiWriteFn write_fn;
    gpointer write_ud;
    PiEventCb event_cb;
    gpointer event_ud;
    GHashTable *pending; /* id -> Pending* */
    guint64 next_id;
    guint64 unmatched_responses;
};

static void pending_free(Pending *e)
{
    if (!e)
        return;
    if (e->timeout_id)
        g_source_remove(e->timeout_id);
    if (e->destroy)
        e->destroy(e->user_data);
    g_free(e->id);
    g_free(e->command);
    g_free(e);
}

static gboolean on_pending_timeout(gpointer data)
{
    Pending *e = data;
    e->timeout_id = 0; /* source is being removed by GLib */
    if (e->proto && e->proto->pending && e->id)
        g_hash_table_steal(e->proto->pending, e->id);
    /* Move ownership locally before invoking user callback. */
    PiResponseCb cb = e->cb;
    gpointer ud = e->user_data;
    GDestroyNotify destroy = e->destroy;
    char *id = e->id;
    char *command = e->command;
    e->id = NULL;
    e->command = NULL;
    e->destroy = NULL;
    if (cb)
        cb(FALSE, command, "command timed out", NULL, ud);
    if (destroy)
        destroy(ud);
    g_free(id);
    g_free(command);
    g_free(e);
    return G_SOURCE_REMOVE;
}

PiProtocol *pi_protocol_new(PiWriteFn write_fn, gpointer write_user_data)
{
    PiProtocol *p = g_new0(PiProtocol, 1);
    p->write_fn = write_fn;
    p->write_ud = write_user_data;
    p->pending = g_hash_table_new_full(g_str_hash, g_str_equal, NULL,
                                       (GDestroyNotify)pending_free);
    p->next_id = 1;
    return p;
}

void pi_protocol_free(PiProtocol *p)
{
    if (!p)
        return;
    if (p->pending) {
        /* Detach proto so pending_free's source removals don't touch freed table. */
        GHashTableIter it;
        gpointer k, v;
        g_hash_table_iter_init(&it, p->pending);
        while (g_hash_table_iter_next(&it, &k, &v)) {
            Pending *e = v;
            e->proto = NULL;
        }
        g_hash_table_destroy(p->pending);
        p->pending = NULL;
    }
    g_free(p);
}

void pi_protocol_set_event_cb(PiProtocol *p, PiEventCb cb, gpointer user_data)
{
    g_return_if_fail(p != NULL);
    p->event_cb = cb;
    p->event_ud = user_data;
}

static JsonObject *build_command(const char *id, const char *type,
                                 JsonObject *payload)
{
    JsonObject *cmd = json_object_new();
    json_object_set_string_member(cmd, "id", id);
    json_object_set_string_member(cmd, "type", type);
    if (payload) {
        GList *members = json_object_get_members(payload);
        for (GList *l = members; l; l = l->next) {
            const char *name = l->data;
            if (g_strcmp0(name, "id") == 0 || g_strcmp0(name, "type") == 0)
                continue;
            JsonNode *val = json_object_get_member(payload, name);
            json_object_set_member(cmd, name, json_node_copy(val));
        }
        g_list_free(members);
    }
    return cmd;
}

static gboolean send_object(PiProtocol *p, JsonObject *obj, gboolean take_ownership)
{
    char *json = pi_json_object_to_string(obj);
    if (take_ownership)
        json_object_unref(obj);
    if (!json)
        return FALSE;
    size_t n = strlen(json);
    gboolean need_nl = (n == 0 || json[n - 1] != '\n');
    char *buf = g_malloc(n + (need_nl ? 2 : 1));
    memcpy(buf, json, n);
    size_t total = n;
    if (need_nl) {
        buf[total++] = '\n';
        buf[total] = '\0';
    }
    g_free(json);
    gboolean ok = p->write_fn ? p->write_fn(buf, total, p->write_ud) : FALSE;
    g_free(buf);
    return ok;
}

gboolean pi_protocol_send_raw(PiProtocol *p, JsonObject *payload,
                              const char *id, const char *type)
{
    g_return_val_if_fail(p != NULL, FALSE);
    g_return_val_if_fail(type != NULL, FALSE);
    char *auto_id = NULL;
    if (!id) {
        auto_id = g_strdup_printf("req-%" G_GUINT64_FORMAT, p->next_id++);
        id = auto_id;
    }
    JsonObject *cmd = build_command(id, type, payload);
    gboolean ok = send_object(p, cmd, TRUE);
    g_free(auto_id);
    return ok;
}

gboolean pi_protocol_request_id(PiProtocol *p, const char *type,
                                JsonObject *payload, guint timeout_ms,
                                PiResponseCb cb, gpointer user_data,
                                GDestroyNotify user_data_destroy,
                                char **out_id)
{
    g_return_val_if_fail(p != NULL, FALSE);
    g_return_val_if_fail(type != NULL, FALSE);

    char *id = g_strdup_printf("req-%" G_GUINT64_FORMAT, p->next_id++);
    JsonObject *cmd = build_command(id, type, payload);

    Pending *e = g_new0(Pending, 1);
    e->proto = p;
    e->id = g_strdup(id);
    e->command = g_strdup(type);
    e->cb = cb;
    e->user_data = user_data;
    e->destroy = user_data_destroy;

    /* Register before writing so a synchronous write path can never race. */
    g_hash_table_insert(p->pending, e->id, e);

    if (!send_object(p, cmd, TRUE)) {
        g_hash_table_remove(p->pending, e->id);
        g_free(id);
        return FALSE;
    }

    if (timeout_ms > 0) {
        e->timeout_id = g_timeout_add(timeout_ms, on_pending_timeout, e);
    }
    if (out_id)
        *out_id = g_strdup(id);
    g_free(id);
    return TRUE;
}

gboolean pi_protocol_request(PiProtocol *p, const char *type, JsonObject *payload,
                             guint timeout_ms, PiResponseCb cb, gpointer user_data,
                             GDestroyNotify user_data_destroy)
{
    return pi_protocol_request_id(p, type, payload, timeout_ms, cb, user_data,
                                  user_data_destroy, NULL);
}

void pi_protocol_handle_line(PiProtocol *p, const char *line, size_t len)
{
    g_return_if_fail(p != NULL);
    if (!line || len == 0)
        return;

    JsonParser *parser = json_parser_new();
    GError *err = NULL;
    if (!json_parser_load_from_data(parser, line, (gssize)len, &err)) {
        g_warning("pi protocol: invalid JSON frame (%zu bytes): %s", len,
                  err ? err->message : "unknown error");
        g_clear_error(&err);
        g_object_unref(parser);
        return;
    }
    JsonNode *root = json_parser_get_root(parser);
    if (!root || JSON_NODE_TYPE(root) != JSON_NODE_OBJECT) {
        g_warning("pi protocol: record is not a JSON object");
        g_object_unref(parser);
        return;
    }
    JsonObject *obj = json_node_get_object(root);
    const char *type = pi_json_obj_get_string(obj, "type");
    if (!type) {
        g_warning("pi protocol: record missing string type");
        g_object_unref(parser);
        return;
    }

    if (g_strcmp0(type, "response") == 0) {
        const char *id = pi_json_obj_get_string(obj, "id");
        const char *command = pi_json_obj_get_string(obj, "command");
        const char *error = pi_json_obj_get_string(obj, "error");
        gboolean success = pi_json_obj_get_bool(obj, "success", FALSE);
        JsonNode *data = json_object_has_member(obj, "data")
            ? json_object_get_member(obj, "data") : NULL;

        Pending *e = (id && p->pending) ? g_hash_table_lookup(p->pending, id) : NULL;
        if (!e) {
            p->unmatched_responses++;
            g_object_unref(parser);
            return;
        }
        /* Remove from table without freeing yet. */
        g_hash_table_steal(p->pending, e->id);
        if (e->timeout_id) {
            g_source_remove(e->timeout_id);
            e->timeout_id = 0;
        }
        const char *cmd_name = command ? command : e->command;
        if (e->cb)
            e->cb(success, cmd_name, success ? NULL : (error ? error : "command failed"),
                  data, e->user_data);
        if (e->destroy)
            e->destroy(e->user_data);
        g_free(e->id);
        g_free(e->command);
        g_free(e);
        g_object_unref(parser);
        return;
    }

    if (p->event_cb)
        p->event_cb(obj, p->event_ud);
    g_object_unref(parser);
}

guint pi_protocol_pending_count(PiProtocol *p)
{
    return p ? g_hash_table_size(p->pending) : 0;
}
