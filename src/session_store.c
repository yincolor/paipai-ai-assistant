#include "session_store.h"
#include "i18n.h"

#include "cJSON.h"
#include <gio/gio.h>
#include <string.h>
#include <glib/gstdio.h>
#include <sys/stat.h>

typedef struct {
    gint64 size;
    gint64 mtime_sec;
    gint64 mtime_nsec;
    gint64 message_count;
    char *id;
    char *name;
    char *cwd;
    char *preview;
    char *model;
} CacheEntry;

typedef struct {
    GPtrArray *out;
    GHashTable *old_cache;
    GHashTable *new_cache;
    gboolean changed;
} ScanState;

static void cache_entry_free(gpointer data)
{
    CacheEntry *e = data;
    if (!e)
        return;
    g_free(e->id);
    g_free(e->name);
    g_free(e->cwd);
    g_free(e->preview);
    g_free(e->model);
    g_free(e);
}

void ada_session_info_free(gpointer data)
{
    AdaSessionInfo *s = data;
    if (!s)
        return;
    g_free(s->path);
    g_free(s->id);
    g_free(s->name);
    g_free(s->cwd);
    g_free(s->preview);
    g_free(s->model);
    g_free(s);
}

char *ada_sessions_default_dir(void)
{
    const char *env = g_getenv("PI_CODING_AGENT_SESSION_DIR");
    if (env && *env)
        return g_strdup(env);
    return g_build_filename(g_get_home_dir(), ".pi", "agent", "sessions", NULL);
}

static char *session_cache_path(void)
{
    if (g_getenv("ADA_NO_SESSION_CACHE"))
        return NULL;
    const char *env = g_getenv("ADA_SESSION_CACHE");
    if (env && *env)
        return g_strdup(env);
    return g_build_filename(g_get_user_cache_dir(), "paipai-ai-assistant",
                            "session_index.json", NULL);
}

static const char *cj_get_string(cJSON *obj, const char *name)
{
    cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, name);
    if (!item || !cJSON_IsString(item))
        return NULL;
    return item->valuestring;
}

static gint64 cj_get_int(cJSON *obj, const char *name, gint64 fallback)
{
    cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, name);
    if (!item || !cJSON_IsNumber(item))
        return fallback;
    return (gint64)item->valuedouble;
}

static char *extract_user_preview(cJSON *msg)
{
    GString *out = g_string_new(NULL);
    cJSON *cn = cJSON_GetObjectItemCaseSensitive(msg, "content");
    if (!cn)
        return g_string_free(out, FALSE);
    if (cJSON_IsString(cn)) {
        if (cn->valuestring)
            g_string_append(out, cn->valuestring);
    } else if (cJSON_IsArray(cn)) {
        cJSON *item;
        for (item = cn->child; item && out->len < 160; item = item->next) {
            if (!cJSON_IsObject(item))
                continue;
            const char *type = cj_get_string(item, "type");
            if (g_strcmp0(type, "text") == 0) {
                const char *text = cj_get_string(item, "text");
                if (text) {
                    if (out->len)
                        g_string_append_c(out, ' ');
                    g_string_append(out, text);
                }
            } else if (g_strcmp0(type, "image") == 0) {
                if (out->len)
                    g_string_append_c(out, ' ');
                g_string_append(out, tr("[图片]"));
            }
        }
    }
    for (gsize i = 0; i < out->len; i++) {
        if (out->str[i] == '\n' || out->str[i] == '\r' ||
            out->str[i] == '\t')
            out->str[i] = ' ';
    }
    g_strstrip(out->str);
    if (out->len > 80) {
        gsize cut = 80;
        while (cut > 0 && (((unsigned char)out->str[cut]) & 0xC0) == 0x80)
            cut--;
        g_string_truncate(out, cut);
        g_string_append(out, "…");
    }
    return g_string_free(out, FALSE);
}

static cJSON *parse_json_line(const char *line, size_t len)
{
    if (!line || len == 0)
        return NULL;
    cJSON *root = cJSON_ParseWithLength(line, len);
    if (!root)
        return NULL;
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return NULL;
    }
    return root;
}

static void parse_session_file(const char *path, AdaSessionInfo *info)
{
    GFile *file = g_file_new_for_path(path);
    GFileInputStream *fis = g_file_read(file, NULL, NULL);
    g_object_unref(file);
    if (!fis)
        return;
    GDataInputStream *dis = g_data_input_stream_new(G_INPUT_STREAM(fis));
    g_object_unref(fis);
    char *line = NULL;
    gsize len = 0;
    while ((line = g_data_input_stream_read_line(dis, &len, NULL, NULL))) {
        if (strstr(line, "\"type\":\"session\"") &&
            strstr(line, "\"cwd\"")) {
            cJSON *o = parse_json_line(line, len);
            if (o) {
                const char *id = cj_get_string(o, "id");
                const char *cwd = cj_get_string(o, "cwd");
                if (id)
                    info->id = g_strdup(id);
                if (cwd)
                    info->cwd = g_strdup(cwd);
                cJSON_Delete(o);
            }
        } else if (strstr(line, "\"type\":\"session_info\"")) {
            cJSON *o = parse_json_line(line, len);
            if (o) {
                const char *name = cj_get_string(o, "name");
                if (name) {
                    g_free(info->name);
                    info->name = g_strdup(name);
                }
                cJSON_Delete(o);
            }
        } else if (strstr(line, "\"type\":\"message\"")) {
            info->message_count++;
            if (!info->preview && strstr(line, "\"role\":\"user\"")) {
                cJSON *o = parse_json_line(line, len);
                if (o) {
                    cJSON *mn = cJSON_GetObjectItemCaseSensitive(o, "message");
                    if (mn && cJSON_IsObject(mn))
                        info->preview = extract_user_preview(mn);
                    cJSON_Delete(o);
                }
            }
        } else if (strstr(line, "\"type\":\"model_change\"")) {
            cJSON *o = parse_json_line(line, len);
            if (o) {
                const char *mid = cj_get_string(o, "modelId");
                if (mid) {
                    g_free(info->model);
                    info->model = g_strdup(mid);
                }
                cJSON_Delete(o);
            }
        }
        g_free(line);
    }
    g_object_unref(dis);
}

static GHashTable *cache_load(const char *path, gboolean *existed)
{
    GHashTable *table = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                              cache_entry_free);
    if (existed)
        *existed = FALSE;
    if (!path || !*path)
        return table;
    char *data = NULL;
    gsize len = 0;
    if (!g_file_get_contents(path, &data, &len, NULL))
        return table;
    if (existed)
        *existed = TRUE;
    cJSON *root = cJSON_ParseWithLength(data, len);
    g_free(data);
    if (!root)
        return table;
    cJSON *entries = cJSON_GetObjectItemCaseSensitive(root, "entries");
    if (entries && cJSON_IsObject(entries)) {
        for (cJSON *child = entries->child; child; child = child->next) {
            if (!child->string || !cJSON_IsObject(child))
                continue;
            CacheEntry *e = g_new0(CacheEntry, 1);
            e->size = cj_get_int(child, "size", -1);
            e->mtime_sec = cj_get_int(child, "mtime_s", -1);
            e->mtime_nsec = cj_get_int(child, "mtime_ns", 0);
            e->message_count = cj_get_int(child, "message_count", 0);
            const char *s;
            if ((s = cj_get_string(child, "id")) != NULL)
                e->id = g_strdup(s);
            if ((s = cj_get_string(child, "name")) != NULL)
                e->name = g_strdup(s);
            if ((s = cj_get_string(child, "cwd")) != NULL)
                e->cwd = g_strdup(s);
            if ((s = cj_get_string(child, "preview")) != NULL)
                e->preview = g_strdup(s);
            if ((s = cj_get_string(child, "model")) != NULL)
                e->model = g_strdup(s);
            if (e->size >= 0 && e->mtime_sec >= 0)
                g_hash_table_insert(table, g_strdup(child->string), e);
            else
                cache_entry_free(e);
        }
    }
    cJSON_Delete(root);
    return table;
}

static void cache_set_string(cJSON *obj, const char *name, const char *value)
{
    if (value && *value)
        cJSON_AddStringToObject(obj, name, value);
}

static void cache_save(const char *path, GHashTable *table)
{
    if (!path || !*path)
        return;
    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);

    cJSON *root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "version", 1);
    cJSON *entries = cJSON_AddObjectToObject(root, "entries");
    GHashTableIter it;
    gpointer k, v;
    g_hash_table_iter_init(&it, table);
    while (g_hash_table_iter_next(&it, &k, &v)) {
        CacheEntry *e = v;
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "size", (double)e->size);
        cJSON_AddNumberToObject(o, "mtime_s", (double)e->mtime_sec);
        cJSON_AddNumberToObject(o, "mtime_ns", (double)e->mtime_nsec);
        cJSON_AddNumberToObject(o, "message_count", (double)e->message_count);
        cache_set_string(o, "id", e->id);
        cache_set_string(o, "name", e->name);
        cache_set_string(o, "cwd", e->cwd);
        cache_set_string(o, "preview", e->preview);
        cache_set_string(o, "model", e->model);
        cJSON_AddItemToObject(entries, (const char *)k, o);
    }
    char *out = cJSON_PrintUnformatted(root);
    if (out) {
        g_file_set_contents(path, out, -1, NULL);
        cJSON_free(out);
    }
    cJSON_Delete(root);
}

static CacheEntry *cache_entry_from_info(AdaSessionInfo *info, gint64 size,
                                         gint64 mtime_sec, gint64 mtime_nsec)
{
    CacheEntry *e = g_new0(CacheEntry, 1);
    e->size = size;
    e->mtime_sec = mtime_sec;
    e->mtime_nsec = mtime_nsec;
    e->message_count = info->message_count;
    e->id = g_strdup(info->id);
    e->name = g_strdup(info->name);
    e->cwd = g_strdup(info->cwd);
    e->preview = g_strdup(info->preview);
    e->model = g_strdup(info->model);
    return e;
}

static AdaSessionInfo *info_from_cache(const char *path, CacheEntry *e)
{
    AdaSessionInfo *info = g_new0(AdaSessionInfo, 1);
    info->path = g_strdup(path);
    info->id = g_strdup(e->id);
    info->name = g_strdup(e->name);
    info->cwd = g_strdup(e->cwd);
    info->preview = g_strdup(e->preview);
    info->model = g_strdup(e->model);
    info->message_count = e->message_count;
    info->mtime = e->mtime_sec * G_GINT64_CONSTANT(1000000) +
                  e->mtime_nsec / 1000;
    return info;
}

static void scan_dir(ScanState *state, const char *dir, int depth)
{
    GDir *d = g_dir_open(dir, 0, NULL);
    if (!d)
        return;
    const char *name;
    while ((name = g_dir_read_name(d))) {
        char *path = g_build_filename(dir, name, NULL);
        if (g_str_has_suffix(name, ".jsonl")) {
            GStatBuf st;
            if (g_stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
                gint64 mtime_sec = (gint64)st.st_mtim.tv_sec;
                gint64 mtime_nsec = (gint64)st.st_mtim.tv_nsec;
                CacheEntry *ce = g_hash_table_lookup(state->old_cache, path);
                if (ce && ce->size == (gint64)st.st_size &&
                    ce->mtime_sec == mtime_sec &&
                    ce->mtime_nsec == mtime_nsec) {
                    /* Cache hit: move ownership to new cache. */
                    gpointer old_key = NULL, old_value = NULL;
                    if (g_hash_table_steal_extended(state->old_cache, path,
                                                    &old_key, &old_value)) {
                        g_free(old_key); /* new_cache owns a fresh key copy */
                        ce = old_value;
                        g_hash_table_insert(state->new_cache,
                                            g_strdup(path), ce);
                        g_ptr_array_add(state->out, info_from_cache(path, ce));
                    }
                } else {
                    if (ce)
                        g_hash_table_remove(state->old_cache, path);
                    AdaSessionInfo *info = g_new0(AdaSessionInfo, 1);
                    info->path = g_strdup(path);
                    info->mtime = mtime_sec * G_GINT64_CONSTANT(1000000) +
                                  mtime_nsec / 1000;
                    parse_session_file(path, info);
                    if (!info->id)
                        info->id = g_strdup(name);
                    CacheEntry *fresh = cache_entry_from_info(
                        info, (gint64)st.st_size, mtime_sec, mtime_nsec);
                    g_hash_table_insert(state->new_cache, g_strdup(path), fresh);
                    g_ptr_array_add(state->out, info);
                    state->changed = TRUE;
                }
            }
        } else if (depth < 2) {
            GStatBuf st;
            if (g_stat(path, &st) == 0 && S_ISDIR(st.st_mode))
                scan_dir(state, path, depth + 1);
        }
        g_free(path);
    }
    g_dir_close(d);
}

static gint compare_mtime_desc(gconstpointer a, gconstpointer b)
{
    const AdaSessionInfo *sa = *(const AdaSessionInfo *const *)a;
    const AdaSessionInfo *sb = *(const AdaSessionInfo *const *)b;
    if (sa->mtime < sb->mtime)
        return 1;
    if (sa->mtime > sb->mtime)
        return -1;
    return g_strcmp0(sa->path, sb->path);
}

GPtrArray *ada_sessions_scan(const char *root)
{
    GPtrArray *out = g_ptr_array_new_with_free_func(ada_session_info_free);
    char *default_root = NULL;
    if (!root || !*root) {
        default_root = ada_sessions_default_dir();
        root = default_root;
    }

    char *cache_path = session_cache_path();
    gboolean cache_existed = FALSE;
    GHashTable *old_cache = cache_load(cache_path, &cache_existed);
    GHashTable *new_cache = g_hash_table_new_full(g_str_hash, g_str_equal,
                                                   g_free, cache_entry_free);
    ScanState state = {
        .out = out,
        .old_cache = old_cache,
        .new_cache = new_cache,
        .changed = !cache_existed
    };
    scan_dir(&state, root, 0);
    if (cache_path && (state.changed || g_hash_table_size(old_cache) > 0))
        cache_save(cache_path, new_cache);

    g_hash_table_destroy(old_cache);
    g_hash_table_destroy(new_cache);
    g_free(cache_path);

    g_ptr_array_sort(out, compare_mtime_desc);
    g_free(default_root);
    return out;
}

char *ada_session_display_name(const AdaSessionInfo *info)
{
    if (!info)
        return g_strdup(tr("(未知会话)"));
    if (info->name && *info->name)
        return g_strdup(info->name);
    if (info->preview && *info->preview)
        return g_strdup(info->preview);
    if (info->id && *info->id)
        return g_strdup(info->id);
    return g_path_get_basename(info->path);
}

gboolean ada_session_matches(const AdaSessionInfo *info, const char *needle)
{
    if (!info)
        return FALSE;
    if (!needle || !*needle)
        return TRUE;
    char *hay = g_utf8_casefold(needle, -1);
    gboolean matched = FALSE;
    const char *fields[] = { info->name, info->preview, info->cwd,
                             info->path, info->id, info->model };
    for (size_t i = 0; i < G_N_ELEMENTS(fields) && !matched; i++) {
        if (!fields[i])
            continue;
        char *folded = g_utf8_casefold(fields[i], -1);
        if (strstr(folded, hay))
            matched = TRUE;
        g_free(folded);
    }
    g_free(hay);
    return matched;
}

gboolean ada_session_delete(const AdaSessionInfo *info)
{
    if (!info || !info->path)
        return FALSE;
    return g_remove(info->path) == 0;
}
