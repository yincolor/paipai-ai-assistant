#define _GNU_SOURCE
#include "session_history.h"
#include "i18n.h"

#include "cJSON.h"
#include <glib/gstdio.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Chunk used when searching backwards for the previous line boundary. It is
 * doubled on demand for very long JSONL lines (large tool results). */
#define HISTORY_READ_CHUNK 65536u

struct AdaHistoryCursor {
    int fd;
    gint64 file_size;
    gint64 pos;          /* next read ends just after a line boundary */
    char *expected_id;   /* parent id we expect while walking the active branch */
    gboolean initialized;
    gboolean eof;
};

void history_item_free(gpointer data)
{
    HistoryItem *item = data;
    if (!item)
        return;
    g_free(item->text);
    g_free(item->thinking);
    g_free(item);
}

static HistoryItem *history_item_new(HistoryKind kind, const char *text,
                                     const char *thinking)
{
    HistoryItem *item = g_new0(HistoryItem, 1);
    item->kind = kind;
    item->text = g_strdup(text);
    item->thinking = g_strdup(thinking);
    return item;
}

static HistoryItem *history_item_new_tool(ToolPhase phase, const char *text)
{
    HistoryItem *item = history_item_new(HISTORY_TOOL, text, NULL);
    item->tool_phase = phase;
    return item;
}

static const char *cj_string(cJSON *obj, const char *name)
{
    cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, name);
    if (!item || !cJSON_IsString(item))
        return NULL;
    return item->valuestring;
}

static char *extract_text(cJSON *msg, gboolean *has_image)
{
    GString *out = g_string_new(NULL);
    cJSON *cn = cJSON_GetObjectItemCaseSensitive(msg, "content");
    if (!cn)
        return g_string_free(out, FALSE);
    if (cJSON_IsString(cn)) {
        if (cn->valuestring)
            g_string_append(out, cn->valuestring);
        return g_string_free(out, FALSE);
    }
    if (!cJSON_IsArray(cn))
        return g_string_free(out, FALSE);
    for (cJSON *item = cn->child; item; item = item->next) {
        if (!cJSON_IsObject(item))
            continue;
        const char *type = cj_string(item, "type");
        if (g_strcmp0(type, "text") == 0) {
            const char *text = cj_string(item, "text");
            if (text) {
                if (out->len > 0)
                    g_string_append_c(out, '\n');
                g_string_append(out, text);
            }
        } else if (g_strcmp0(type, "image") == 0 && has_image) {
            *has_image = TRUE;
        }
    }
    return g_string_free(out, FALSE);
}

static char *extract_thinking(cJSON *msg)
{
    GString *out = g_string_new(NULL);
    cJSON *cn = cJSON_GetObjectItemCaseSensitive(msg, "content");
    if (!cn || !cJSON_IsArray(cn))
        return g_string_free(out, FALSE);
    for (cJSON *item = cn->child; item; item = item->next) {
        if (!cJSON_IsObject(item))
            continue;
        const char *type = cj_string(item, "type");
        const char *thinking = cj_string(item, "thinking");
        if (g_strcmp0(type, "thinking") == 0 && thinking) {
            if (out->len > 0)
                g_string_append_c(out, '\n');
            g_string_append(out, thinking);
        }
    }
    return g_string_free(out, FALSE);
}

/* Collect display items for one message in chronological UI order. */
static void append_message_items(cJSON *msg, GPtrArray *line_items)
{
    const char *role = cj_string(msg, "role");
    if (g_strcmp0(role, "user") == 0) {
        gboolean has_image = FALSE;
        char *text = extract_text(msg, &has_image);
        GString *disp = g_string_new(NULL);
        if (has_image)
            g_string_append(disp, tr("[图片] "));
        if (text && *text)
            g_string_append(disp, text);
        if (disp->len > 0)
            g_ptr_array_add(line_items,
                            history_item_new(HISTORY_USER, disp->str, NULL));
        g_string_free(disp, TRUE);
        g_free(text);
    } else if (g_strcmp0(role, "assistant") == 0) {
        gboolean has_image = FALSE;
        char *text = extract_text(msg, &has_image);
        char *thinking = extract_thinking(msg);
        if ((text && *text) || (thinking && *thinking))
            g_ptr_array_add(line_items, history_item_new(
                HISTORY_ASSISTANT, text ? text : "", thinking ? thinking : ""));
        g_free(text);
        g_free(thinking);

        cJSON *cn = cJSON_GetObjectItemCaseSensitive(msg, "content");
        if (cn && cJSON_IsArray(cn)) {
            for (cJSON *item = cn->child; item; item = item->next) {
                if (!cJSON_IsObject(item))
                    continue;
                if (g_strcmp0(cj_string(item, "type"), "toolCall") != 0)
                    continue;
                const char *name = cj_string(item, "name");
                GString *line = g_string_new(name ? name : "?");
                cJSON *args = cJSON_GetObjectItemCaseSensitive(item, "arguments");
                if (args) {
                    char *args_text = cJSON_PrintUnformatted(args);
                    if (args_text) {
                        g_string_append_c(line, ' ');
                        g_string_append(line, args_text);
                        cJSON_free(args_text);
                    }
                }
                g_ptr_array_add(line_items,
                                history_item_new_tool(TOOL_PHASE_RUN, line->str));
                g_string_free(line, TRUE);
            }
        }
    } else if (g_strcmp0(role, "toolResult") == 0) {
        const char *tool = cj_string(msg, "toolName");
        gboolean is_err = FALSE;
        cJSON *err = cJSON_GetObjectItemCaseSensitive(msg, "isError");
        if (err && cJSON_IsBool(err))
            is_err = cJSON_IsTrue(err);
        gboolean has_image = FALSE;
        char *text = extract_text(msg, &has_image);
        GString *line = g_string_new(tool ? tool : "?");
        g_string_append(line, is_err ? tr(" 失败") : tr(" 完成"));
        if (text && *text) {
            g_string_append(line, "  ");
            g_string_append(line, text);
        }
        g_ptr_array_add(line_items,
                        history_item_new_tool(is_err ? TOOL_PHASE_RESULT_ERROR
                                                     : TOOL_PHASE_RESULT,
                                             line->str));
        g_string_free(line, TRUE);
        g_free(text);
    }
}

static gboolean pread_exact(int fd, gint64 off, void *buf, size_t len)
{
    char *p = buf;
    size_t got = 0;
    while (got < len) {
        ssize_t n = pread(fd, p + got, len - got, (off_t)(off + (gint64)got));
        if (n > 0) {
            got += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        return FALSE;
    }
    return TRUE;
}

static gboolean read_prev_line(AdaHistoryCursor *cur, char **line_out,
                               gsize *len_out)
{
    while (cur->pos > 0) {
        gint64 end = cur->pos;
        char last = 0;
        if (!pread_exact(cur->fd, end - 1, &last, 1))
            return FALSE;
        if (last == '\n')
            end--;
        if (end == 0) {
            cur->pos = 0;
            return FALSE;
        }

        gint64 line_start = 0;
        char *line = NULL;
        gsize line_len = 0;
        gsize cap = HISTORY_READ_CHUNK;
        gint64 chunk_start = end > (gint64)cap ? end - (gint64)cap : 0;
        for (;;) {
            gsize n = (gsize)(end - chunk_start);
            char *buf = g_try_malloc(n ? n : 1);
            if (!buf || !pread_exact(cur->fd, chunk_start, buf, n)) {
                g_free(buf);
                return FALSE;
            }
            char *nl = memrchr(buf, '\n', n);
            if (nl) {
                line_start = chunk_start + (gint64)(nl - buf) + 1;
                line_len = (gsize)(end - line_start);
                line = g_try_malloc(line_len + 1);
                if (!line) {
                    g_free(buf);
                    return FALSE;
                }
                if (line_len > 0)
                    memcpy(line, nl + 1, line_len);
                line[line_len] = '\0';
                g_free(buf);
                break;
            }
            if (chunk_start == 0) {
                line_start = 0;
                line_len = n;
                line = g_try_realloc(buf, line_len + 1);
                if (!line) {
                    g_free(buf);
                    return FALSE;
                }
                line[line_len] = '\0';
                break;
            }
            g_free(buf);
            if (cap > (gsize)G_MAXINT64 / 2)
                cap = (gsize)end;
            else
                cap *= 2;
            chunk_start = end > (gint64)cap ? end - (gint64)cap : 0;
        }
        if (line_len > 0 && line[line_len - 1] == '\r')
            line[--line_len] = '\0';
        cur->pos = line_start;
        *line_out = line;
        *len_out = line_len;
        return TRUE;
    }
    return FALSE;
}

static void process_entry_line(AdaHistoryCursor *cur, cJSON *root,
                               GPtrArray *rev_items)
{
    const char *id = cj_string(root, "id");
    if (!id)
        return;
    if (!cur->expected_id || g_strcmp0(id, cur->expected_id) != 0)
        return;

    GPtrArray *line_items = g_ptr_array_new();
    const char *type = cj_string(root, "type");
    if (g_strcmp0(type, "message") == 0) {
        cJSON *msg = cJSON_GetObjectItemCaseSensitive(root, "message");
        if (msg && cJSON_IsObject(msg))
            append_message_items(msg, line_items);
    }
    /* We walk newest -> oldest, so push this line's items in reverse order;
     * the caller reverses the whole collection back to chronological order. */
    for (guint i = line_items->len; i > 0; i--)
        g_ptr_array_add(rev_items, g_ptr_array_index(line_items, i - 1));
    g_ptr_array_free(line_items, FALSE);

    const char *parent = cj_string(root, "parentId");
    g_free(cur->expected_id);
    cur->expected_id = parent ? g_strdup(parent) : NULL;
    if (!cur->expected_id)
        cur->eof = TRUE;
}

AdaHistoryCursor *ada_history_cursor_new(const char *path)
{
    if (!path || !*path)
        return NULL;
    int fd = g_open(path, O_RDONLY, 0);
    if (fd < 0)
        return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return NULL;
    }
    AdaHistoryCursor *cur = g_new0(AdaHistoryCursor, 1);
    cur->fd = fd;
    cur->file_size = (gint64)st.st_size;
    cur->pos = cur->file_size;
    return cur;
}

void ada_history_cursor_free(AdaHistoryCursor *cur)
{
    if (!cur)
        return;
    if (cur->fd >= 0)
        close(cur->fd);
    g_free(cur->expected_id);
    g_free(cur);
}

GPtrArray *ada_history_cursor_load(AdaHistoryCursor *cur, guint max_items)
{
    GPtrArray *rev = g_ptr_array_new();
    if (cur && cur->fd >= 0 && max_items > 0) {
        while (!cur->eof && cur->pos > 0) {
            char *line = NULL;
            gsize len = 0;
            if (!read_prev_line(cur, &line, &len)) {
                cur->eof = TRUE;
                break;
            }
            if (len > 0) {
                cJSON *root = cJSON_ParseWithLength(line, len);
                if (root) {
                    if (!cur->initialized) {
                        const char *id = cJSON_IsObject(root)
                            ? cj_string(root, "id") : NULL;
                        if (id) {
                            cur->initialized = TRUE;
                            cur->expected_id = g_strdup(id);
                        }
                    }
                    if (cJSON_IsObject(root) && cur->initialized)
                        process_entry_line(cur, root, rev);
                    cJSON_Delete(root);
                }
            }
            g_free(line);
            if (rev->len >= max_items)
                break;
        }
    }
    GPtrArray *result = g_ptr_array_new_with_free_func(history_item_free);
    for (guint i = rev->len; i > 0; i--)
        g_ptr_array_add(result, g_ptr_array_index(rev, i - 1));
    g_ptr_array_free(rev, FALSE);
    return result;
}

gboolean ada_history_cursor_eof(const AdaHistoryCursor *cur)
{
    return !cur || cur->eof || cur->pos <= 0;
}
