#include "pi_core/session_state.h"

#include "pi_core/json_util.h"

typedef struct {
    GString *text;
    char *kind;
    char *tool_name;
    char *tool_id;
} Block;

struct PiSessionState {
    PiAgentStatus status;
    gboolean aborted;
    gboolean is_compacting;
    gboolean auto_compaction;
    gboolean auto_retry;
    gint64 message_count;
    gint64 pending_message_count;
    gint64 is_streaming_flag;
    char *model_id;
    char *provider;
    char *session_file;
    char *session_id;
    char *session_name;
    char *thinking_level;
    char *last_error;
    GString *stream_text;
    GString *stream_thinking;
    GHashTable *blocks; /* contentIndex string -> Block* */
    guint steering_count;
    guint follow_up_count;
    guint64 event_count;
};

static void set_str(char **dst, const char *src)
{
    g_free(*dst);
    *dst = src ? g_strdup(src) : NULL;
}

static void block_free(gpointer p)
{
    Block *b = p;
    if (!b)
        return;
    if (b->text)
        g_string_free(b->text, TRUE);
    g_free(b->kind);
    g_free(b->tool_name);
    g_free(b->tool_id);
    g_free(b);
}

static Block *get_block(PiSessionState *s, gint64 index)
{
    char key[32];
    g_snprintf(key, sizeof(key), "%" G_GINT64_FORMAT, index);
    Block *b = g_hash_table_lookup(s->blocks, key);
    if (!b) {
        b = g_new0(Block, 1);
        b->text = g_string_new(NULL);
        g_hash_table_insert(s->blocks, g_strdup(key), b);
    }
    return b;
}

PiSessionState *pi_session_state_new(void)
{
    PiSessionState *s = g_new0(PiSessionState, 1);
    s->status = PI_AGENT_IDLE;
    s->auto_compaction = TRUE;
    s->auto_retry = TRUE;
    s->stream_text = g_string_new(NULL);
    s->stream_thinking = g_string_new(NULL);
    s->blocks = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, block_free);
    return s;
}

void pi_session_state_free(PiSessionState *s)
{
    if (!s)
        return;
    g_free(s->model_id);
    g_free(s->provider);
    g_free(s->session_file);
    g_free(s->session_id);
    g_free(s->session_name);
    g_free(s->thinking_level);
    g_free(s->last_error);
    g_string_free(s->stream_text, TRUE);
    g_string_free(s->stream_thinking, TRUE);
    g_hash_table_destroy(s->blocks);
    g_free(s);
}

void pi_session_state_note_command_error(PiSessionState *s, const char *command,
                                         const char *error)
{
    if (!s)
        return;
    if (!error)
        return;
    g_free(s->last_error);
    if (command)
        s->last_error = g_strdup_printf("%s: %s", command, error);
    else
        s->last_error = g_strdup(error);
}

void pi_session_state_update_state_data(PiSessionState *s, JsonNode *data)
{
    if (!s || !data || JSON_NODE_TYPE(data) != JSON_NODE_OBJECT)
        return;
    JsonObject *obj = json_node_get_object(data);

    if (json_object_has_member(obj, "model")) {
        JsonNode *mn = json_object_get_member(obj, "model");
        if (mn && JSON_NODE_TYPE(mn) == JSON_NODE_OBJECT) {
            JsonObject *mo = json_node_get_object(mn);
            set_str(&s->model_id, pi_json_obj_get_string(mo, "id"));
            set_str(&s->provider, pi_json_obj_get_string(mo, "provider"));
        }
    }
    if (json_object_has_member(obj, "thinkingLevel"))
        set_str(&s->thinking_level, pi_json_obj_get_string(obj, "thinkingLevel"));
    if (json_object_has_member(obj, "isStreaming")) {
        gboolean streaming = pi_json_obj_get_bool(obj, "isStreaming", FALSE);
        s->is_streaming_flag = streaming;
        if (streaming)
            s->status = PI_AGENT_RUNNING;
        else if (s->status == PI_AGENT_RUNNING)
            s->status = PI_AGENT_IDLE;
    }
    if (json_object_has_member(obj, "isCompacting"))
        s->is_compacting = pi_json_obj_get_bool(obj, "isCompacting", FALSE);
    if (json_object_has_member(obj, "sessionFile"))
        set_str(&s->session_file, pi_json_obj_get_string(obj, "sessionFile"));
    if (json_object_has_member(obj, "sessionId"))
        set_str(&s->session_id, pi_json_obj_get_string(obj, "sessionId"));
    if (json_object_has_member(obj, "sessionName"))
        set_str(&s->session_name, pi_json_obj_get_string(obj, "sessionName"));
    if (json_object_has_member(obj, "autoCompactionEnabled"))
        s->auto_compaction = pi_json_obj_get_bool(obj, "autoCompactionEnabled",
                                                  s->auto_compaction);
    if (json_object_has_member(obj, "autoRetryEnabled"))
        s->auto_retry = pi_json_obj_get_bool(obj, "autoRetryEnabled", s->auto_retry);
    if (json_object_has_member(obj, "messageCount"))
        s->message_count = pi_json_obj_get_int(obj, "messageCount", s->message_count);
    if (json_object_has_member(obj, "pendingMessageCount"))
        s->pending_message_count = pi_json_obj_get_int(obj, "pendingMessageCount",
                                                       s->pending_message_count);
}

static void rebuild_from_message(PiSessionState *s, JsonObject *message)
{
    if (!s || !message)
        return;
    g_string_truncate(s->stream_text, 0);
    g_string_truncate(s->stream_thinking, 0);
    g_hash_table_remove_all(s->blocks);

    JsonNode *content_node = json_object_has_member(message, "content")
        ? json_object_get_member(message, "content") : NULL;
    if (!content_node)
        return;

    if (JSON_NODE_TYPE(content_node) == JSON_NODE_VALUE) {
        if (json_node_get_value_type(content_node) == G_TYPE_STRING) {
            const char *str = json_node_get_string(content_node);
            if (str)
                g_string_append(s->stream_text, str);
        }
        return;
    }
    if (JSON_NODE_TYPE(content_node) != JSON_NODE_ARRAY)
        return;
    JsonArray *arr = json_node_get_array(content_node);
    guint n = json_array_get_length(arr);
    for (guint i = 0; i < n; i++) {
        JsonNode *item = json_array_get_element(arr, i);
        if (!item || JSON_NODE_TYPE(item) != JSON_NODE_OBJECT)
            continue;
        JsonObject *bo = json_node_get_object(item);
        const char *type = pi_json_obj_get_string(bo, "type");
        const char *text = pi_json_obj_get_string(bo, "text");
        const char *thinking = pi_json_obj_get_string(bo, "thinking");
        if (g_strcmp0(type, "text") == 0 && text)
            g_string_append(s->stream_text, text);
        else if (g_strcmp0(type, "thinking") == 0 && thinking)
            g_string_append(s->stream_thinking, thinking);
    }
}

static int cmp_block_key(gconstpointer a, gconstpointer b)
{
    gint64 ia = g_ascii_strtoll((const char *)a, NULL, 10);
    gint64 ib = g_ascii_strtoll((const char *)b, NULL, 10);
    return (ia > ib) - (ia < ib);
}

static void rebuild_stream_from_blocks(PiSessionState *s)
{
    g_string_truncate(s->stream_text, 0);
    g_string_truncate(s->stream_thinking, 0);
    GList *keys = g_hash_table_get_keys(s->blocks);
    keys = g_list_sort(keys, cmp_block_key);
    for (GList *l = keys; l; l = l->next) {
        Block *b = g_hash_table_lookup(s->blocks, l->data);
        if (!b)
            continue;
        if (g_strcmp0(b->kind, "text") == 0)
            g_string_append_len(s->stream_text, b->text->str, (gssize)b->text->len);
        else if (g_strcmp0(b->kind, "thinking") == 0)
            g_string_append_len(s->stream_thinking, b->text->str,
                                (gssize)b->text->len);
    }
    g_list_free(keys);
}

static void handle_message_update(PiSessionState *s, JsonObject *record)
{
    if (!json_object_has_member(record, "assistantMessageEvent"))
        return;
    JsonNode *evn = json_object_get_member(record, "assistantMessageEvent");
    if (!evn || JSON_NODE_TYPE(evn) != JSON_NODE_OBJECT)
        return;
    JsonObject *ev = json_node_get_object(evn);
    const char *type = pi_json_obj_get_string(ev, "type");
    if (!type)
        return;
    gint64 idx = pi_json_obj_get_int(ev, "contentIndex", 0);
    Block *b = get_block(s, idx);
    gboolean changed = FALSE;

    if (g_strcmp0(type, "text_start") == 0) {
        set_str(&b->kind, "text");
        g_string_truncate(b->text, 0);
        changed = TRUE;
    } else if (g_strcmp0(type, "text_delta") == 0) {
        const char *delta = pi_json_obj_get_string(ev, "delta");
        if (delta) {
            set_str(&b->kind, "text");
            g_string_append(b->text, delta);
            changed = TRUE;
        }
    } else if (g_strcmp0(type, "text_end") == 0) {
        const char *content = pi_json_obj_get_string(ev, "content");
        if (content) {
            set_str(&b->kind, "text");
            g_string_assign(b->text, content);
            changed = TRUE;
        }
    } else if (g_strcmp0(type, "thinking_start") == 0) {
        set_str(&b->kind, "thinking");
        g_string_truncate(b->text, 0);
        changed = TRUE;
    } else if (g_strcmp0(type, "thinking_delta") == 0) {
        const char *delta = pi_json_obj_get_string(ev, "delta");
        if (delta) {
            set_str(&b->kind, "thinking");
            g_string_append(b->text, delta);
            changed = TRUE;
        }
    } else if (g_strcmp0(type, "thinking_end") == 0) {
        const char *content = pi_json_obj_get_string(ev, "content");
        if (content) {
            set_str(&b->kind, "thinking");
            g_string_assign(b->text, content);
            changed = TRUE;
        }
    } else if (g_strcmp0(type, "toolcall_start") == 0) {
        set_str(&b->kind, "toolcall");
        set_str(&b->tool_name, pi_json_obj_get_string(ev, "toolName"));
        set_str(&b->tool_id, pi_json_obj_get_string(ev, "id"));
        g_string_truncate(b->text, 0);
    } else if (g_strcmp0(type, "toolcall_delta") == 0) {
        const char *delta = pi_json_obj_get_string(ev, "delta");
        if (delta)
            g_string_append(b->text, delta);
    } else if (g_strcmp0(type, "toolcall_end") == 0) {
        set_str(&b->kind, "toolcall");
    }
    if (changed)
        rebuild_stream_from_blocks(s);
}

static void handle_error_event(PiSessionState *s, JsonObject *record, const char *type)
{
    const char *error = pi_json_obj_get_string(record, "error");
    const char *msg = pi_json_obj_get_string(record, "errorMessage");
    if (!error)
        error = msg;
    if (error)
        set_str(&s->last_error, error);
    else
        set_str(&s->last_error, type);
}

void pi_session_state_handle_event(PiSessionState *s, JsonObject *record)
{
    if (!s || !record)
        return;
    const char *type = pi_json_obj_get_string(record, "type");
    if (!type)
        return;
    s->event_count++;

    if (g_strcmp0(type, "agent_start") == 0) {
        s->status = PI_AGENT_RUNNING;
        s->aborted = FALSE;
        set_str(&s->last_error, NULL);
    } else if (g_strcmp0(type, "agent_end") == 0) {
        /* One low-level run ended; retries/compaction/queued work may follow.
         * Status stays RUNNING until agent_settled. */
    } else if (g_strcmp0(type, "agent_settled") == 0) {
        s->status = PI_AGENT_SETTLED;
        s->aborted = pi_json_obj_get_bool(record, "aborted", FALSE);
        s->is_compacting = FALSE;
        s->is_streaming_flag = 0;
        s->pending_message_count = 0;
    } else if (g_strcmp0(type, "message_start") == 0) {
        JsonNode *mn = json_object_has_member(record, "message")
            ? json_object_get_member(record, "message") : NULL;
        if (mn && JSON_NODE_TYPE(mn) == JSON_NODE_OBJECT) {
            JsonObject *mo = json_node_get_object(mn);
            const char *role = pi_json_obj_get_string(mo, "role");
            if (g_strcmp0(role, "assistant") == 0) {
                g_string_truncate(s->stream_text, 0);
                g_string_truncate(s->stream_thinking, 0);
                g_hash_table_remove_all(s->blocks);
            }
        }
    } else if (g_strcmp0(type, "message_update") == 0) {
        handle_message_update(s, record);
    } else if (g_strcmp0(type, "message_end") == 0) {
        JsonNode *mn = json_object_has_member(record, "message")
            ? json_object_get_member(record, "message") : NULL;
        if (mn && JSON_NODE_TYPE(mn) == JSON_NODE_OBJECT) {
            JsonObject *mo = json_node_get_object(mn);
            const char *role = pi_json_obj_get_string(mo, "role");
            if (g_strcmp0(role, "assistant") == 0) {
                rebuild_from_message(s, mo);
                const char *stop = pi_json_obj_get_string(mo, "stopReason");
                if (g_strcmp0(stop, "error") == 0) {
                    const char *em = pi_json_obj_get_string(mo, "errorMessage");
                    if (em)
                        set_str(&s->last_error, em);
                }
            }
        }
    } else if (g_strcmp0(type, "tool_execution_end") == 0) {
        gboolean is_error = pi_json_obj_get_bool(record, "isError", FALSE);
        if (is_error) {
            const char *name = pi_json_obj_get_string(record, "toolName");
            char *msg = name ? g_strdup_printf("tool %s failed", name)
                             : g_strdup("tool failed");
            set_str(&s->last_error, msg);
            g_free(msg);
        }
    } else if (g_strcmp0(type, "compaction_start") == 0) {
        s->is_compacting = TRUE;
    } else if (g_strcmp0(type, "compaction_end") == 0) {
        s->is_compacting = FALSE;
        const char *em = pi_json_obj_get_string(record, "errorMessage");
        if (em)
            set_str(&s->last_error, em);
    } else if (g_strcmp0(type, "auto_retry_start") == 0) {
        const char *em = pi_json_obj_get_string(record, "errorMessage");
        if (em)
            set_str(&s->last_error, em);
    } else if (g_strcmp0(type, "auto_retry_end") == 0) {
        gboolean ok = pi_json_obj_get_bool(record, "success", FALSE);
        if (!ok) {
            const char *fe = pi_json_obj_get_string(record, "finalError");
            if (fe)
                set_str(&s->last_error, fe);
        }
    } else if (g_strcmp0(type, "extension_error") == 0) {
        handle_error_event(s, record, type);
    } else if (g_strcmp0(type, "queue_update") == 0) {
        s->steering_count = 0;
        s->follow_up_count = 0;
        JsonNode *sn = json_object_has_member(record, "steering")
            ? json_object_get_member(record, "steering") : NULL;
        JsonNode *fn = json_object_has_member(record, "followUp")
            ? json_object_get_member(record, "followUp") : NULL;
        if (sn && JSON_NODE_TYPE(sn) == JSON_NODE_ARRAY)
            s->steering_count = json_array_get_length(json_node_get_array(sn));
        if (fn && JSON_NODE_TYPE(fn) == JSON_NODE_ARRAY)
            s->follow_up_count = json_array_get_length(json_node_get_array(fn));
    } else if (g_strcmp0(type, "thinking_level_changed") == 0) {
        set_str(&s->thinking_level, pi_json_obj_get_string(record, "level"));
    } else if (g_strcmp0(type, "session_info_changed") == 0) {
        if (json_object_has_member(record, "name"))
            set_str(&s->session_name, pi_json_obj_get_string(record, "name"));
        else
            set_str(&s->session_name, NULL);
    }
}

PiAgentStatus pi_session_state_status(const PiSessionState *s)
{
    return s ? s->status : PI_AGENT_IDLE;
}

const char *pi_session_state_status_name(const PiSessionState *s)
{
    switch (pi_session_state_status(s)) {
    case PI_AGENT_RUNNING:
        return "running";
    case PI_AGENT_SETTLED:
        return "settled";
    case PI_AGENT_IDLE:
    default:
        return "idle";
    }
}

gboolean pi_session_state_is_streaming(const PiSessionState *s)
{
    return s && (s->status == PI_AGENT_RUNNING);
}
gboolean pi_session_state_is_compacting(const PiSessionState *s)
{
    return s && s->is_compacting;
}
gboolean pi_session_state_aborted(const PiSessionState *s)
{
    return s && s->aborted;
}
const char *pi_session_state_model_id(const PiSessionState *s)
{
    return s ? s->model_id : NULL;
}
const char *pi_session_state_provider(const PiSessionState *s)
{
    return s ? s->provider : NULL;
}
const char *pi_session_state_session_file(const PiSessionState *s)
{
    return s ? s->session_file : NULL;
}
const char *pi_session_state_session_id(const PiSessionState *s)
{
    return s ? s->session_id : NULL;
}
const char *pi_session_state_session_name(const PiSessionState *s)
{
    return s ? s->session_name : NULL;
}
const char *pi_session_state_thinking_level(const PiSessionState *s)
{
    return s ? s->thinking_level : NULL;
}
const char *pi_session_state_last_error(const PiSessionState *s)
{
    return s ? s->last_error : NULL;
}
const char *pi_session_state_stream_text(const PiSessionState *s)
{
    return s ? s->stream_text->str : NULL;
}
const char *pi_session_state_stream_thinking(const PiSessionState *s)
{
    return s ? s->stream_thinking->str : NULL;
}
gint64 pi_session_state_message_count(const PiSessionState *s)
{
    return s ? s->message_count : 0;
}
gint64 pi_session_state_pending_message_count(const PiSessionState *s)
{
    return s ? s->pending_message_count : 0;
}
guint pi_session_state_steering_count(const PiSessionState *s)
{
    return s ? s->steering_count : 0;
}
guint pi_session_state_follow_up_count(const PiSessionState *s)
{
    return s ? s->follow_up_count : 0;
}
gboolean pi_session_state_auto_compaction(const PiSessionState *s)
{
    return s && s->auto_compaction;
}
gboolean pi_session_state_auto_retry(const PiSessionState *s)
{
    return s && s->auto_retry;
}
