#include "session_store.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <utime.h>
#include <unistd.h>

static void write_file(const char *path, const char *content)
{
    GError *err = NULL;
    g_assert_true(g_file_set_contents(path, content, -1, &err));
    g_assert_no_error(err);
}

static void test_scan_and_filter(void)
{
    GError *err = NULL;
    char *tmp = g_dir_make_tmp("ada-sessions-test-XXXXXX", &err);
    g_assert_no_error(err);
    char *sub = g_build_filename(tmp, "--tmp-project--", NULL);
    g_assert_cmpint(g_mkdir_with_parents(sub, 0700), ==, 0);
    char *p1 = g_build_filename(sub, "a.jsonl", NULL);
    char *p2 = g_build_filename(sub, "b.jsonl", NULL);
    write_file(p1,
        "{\"type\":\"session\",\"version\":3,\"id\":\"id-a\",\"timestamp\":\"2026-01-01T00:00:00Z\",\"cwd\":\"/tmp/project\"}\n"
        "{\"type\":\"message\",\"id\":\"m1\",\"parentId\":null,\"timestamp\":\"2026-01-01T00:00:01Z\",\"message\":{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":\"Hello sidebar session\"}]}}\n"
        "{\"type\":\"session_info\",\"id\":\"n1\",\"parentId\":\"m1\",\"timestamp\":\"2026-01-01T00:00:02Z\",\"name\":\"Named Session\"}\n");
    write_file(p2,
        "{\"type\":\"session\",\"version\":3,\"id\":\"id-b\",\"timestamp\":\"2026-01-02T00:00:00Z\",\"cwd\":\"/tmp/other\"}\n"
        "{\"type\":\"message\",\"id\":\"m2\",\"parentId\":null,\"timestamp\":\"2026-01-02T00:00:01Z\",\"message\":{\"role\":\"user\",\"content\":\"image request\"}}\n");
    /* Ensure deterministic ordering by mtime. */
    struct utimbuf t1 = { 1000, 1000 };
    g_assert_cmpint(g_utime(p1, &t1), ==, 0);
    struct utimbuf t2 = { 2000, 2000 };
    g_assert_cmpint(g_utime(p2, &t2), ==, 0);

    GPtrArray *list = ada_sessions_scan(tmp);
    g_assert_cmpuint(list->len, ==, 2);
    AdaSessionInfo *first = g_ptr_array_index(list, 0);
    AdaSessionInfo *second = g_ptr_array_index(list, 1);
    g_assert_cmpstr(first->id, ==, "id-b");
    g_assert_cmpstr(first->cwd, ==, "/tmp/other");
    g_assert_cmpstr(first->preview, ==, "image request");
    g_assert_cmpstr(second->id, ==, "id-a");
    g_assert_cmpstr(second->name, ==, "Named Session");
    g_assert_cmpstr(second->cwd, ==, "/tmp/project");
    g_assert_cmpint(second->message_count, ==, 1);
    g_assert_true(ada_session_matches(second, "named"));
    g_assert_true(ada_session_matches(second, "sidebar"));
    g_assert_true(ada_session_matches(second, "/tmp/project"));
    g_assert_false(ada_session_matches(second, "zzz"));
    char *disp = ada_session_display_name(second);
    g_assert_cmpstr(disp, ==, "Named Session");
    g_free(disp);

    /* Second scan should hit the metadata cache and produce identical data. */
    GPtrArray *cached = ada_sessions_scan(tmp);
    g_assert_cmpuint(cached->len, ==, 2);
    AdaSessionInfo *cached_first = g_ptr_array_index(cached, 0);
    g_assert_cmpstr(cached_first->id, ==, "id-b");
    g_assert_cmpstr(cached_first->preview, ==, "image request");
    g_ptr_array_free(cached, TRUE);

    /* Appending to a session invalidates only that cache entry. */
    GString *updated = g_string_new(NULL);
    g_string_append(updated,
        "{\"type\":\"session\",\"version\":3,\"id\":\"id-b\",\"cwd\":\"/tmp/other\"}\n"
        "{\"type\":\"message\",\"id\":\"m2\",\"message\":{\"role\":\"user\",\"content\":\"image request\"}}\n"
        "{\"type\":\"session_info\",\"name\":\"Renamed B\"}\n");
    write_file(p2, updated->str);
    g_string_free(updated, TRUE);
    struct utimbuf t3 = { 3000, 3000 };
    g_assert_cmpint(g_utime(p2, &t3), ==, 0);
    GPtrArray *rescan = ada_sessions_scan(tmp);
    g_assert_cmpuint(rescan->len, ==, 2);
    AdaSessionInfo *renamed = g_ptr_array_index(rescan, 0);
    g_assert_cmpstr(renamed->name, ==, "Renamed B");
    g_assert_cmpint(renamed->message_count, ==, 1);
    g_ptr_array_free(rescan, TRUE);

    g_assert_true(ada_session_delete(first));
    g_assert_false(g_file_test(p2, G_FILE_TEST_EXISTS));
    g_ptr_array_free(list, TRUE);
    g_free(p1);
    g_free(p2);
    g_free(sub);
    g_rmdir(tmp);
    g_free(tmp);
}

int main(void)
{
    char *cache_dir = g_dir_make_tmp("ada-session-cache-test-XXXXXX", NULL);
    char *cache_path = g_build_filename(cache_dir, "index.json", NULL);
    g_setenv("ADA_SESSION_CACHE", cache_path, TRUE);
    test_scan_and_filter();
    g_remove(cache_path);
    g_rmdir(cache_dir);
    g_free(cache_path);
    g_free(cache_dir);
    g_print("test_session_store: OK\n");
    return 0;
}
