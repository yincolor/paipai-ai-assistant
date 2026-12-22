#include "session_history.h"
#include "i18n.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

static void append_line(GString *s, const char *line)
{
    g_string_append(s, line);
    g_string_append_c(s, '\n');
}

static void test_lazy_tail_and_branch(void)
{
    GString *jsonl = g_string_new(NULL);
    append_line(jsonl,
        "{\"type\":\"session\",\"version\":3,\"id\":\"sid\",\"cwd\":\"/tmp\"}");
    append_line(jsonl,
        "{\"type\":\"message\",\"id\":\"u1\",\"parentId\":null,"
        "\"message\":{\"role\":\"user\",\"content\":\"first question\"}}");
    append_line(jsonl,
        "{\"type\":\"message\",\"id\":\"a1\",\"parentId\":\"u1\","
        "\"message\":{\"role\":\"assistant\",\"content\":[{\"type\":\"text\",\"text\":\"first answer\"}]}}");
    /* Abandoned branch from u1: must be skipped when walking from leaf. */
    append_line(jsonl,
        "{\"type\":\"message\",\"id\":\"u_old\",\"parentId\":\"u1\","
        "\"message\":{\"role\":\"user\",\"content\":\"abandoned\"}}");
    append_line(jsonl,
        "{\"type\":\"message\",\"id\":\"u2\",\"parentId\":\"a1\","
        "\"message\":{\"role\":\"user\",\"content\":\"second question\"}}");
    append_line(jsonl,
        "{\"type\":\"message\",\"id\":\"a2\",\"parentId\":\"u2\","
        "\"message\":{\"role\":\"assistant\",\"content\":[{\"type\":\"text\",\"text\":\"second answer\"}]}}");

    GError *err = NULL;
    char *dir = g_dir_make_tmp("ada-hist-test-XXXXXX", &err);
    g_assert_no_error(err);
    char *path = g_build_filename(dir, "s.jsonl", NULL);
    g_assert_true(g_file_set_contents(path, jsonl->str, (gssize)jsonl->len, &err));
    g_assert_no_error(err);
    g_string_free(jsonl, TRUE);

    AdaHistoryCursor *cur = ada_history_cursor_new(path);
    g_assert_nonnull(cur);
    g_assert_false(ada_history_cursor_eof(cur));

    GPtrArray *batch1 = ada_history_cursor_load(cur, 2);
    g_assert_cmpuint(batch1->len, ==, 2);
    HistoryItem *i0 = g_ptr_array_index(batch1, 0);
    HistoryItem *i1 = g_ptr_array_index(batch1, 1);
    g_assert_cmpstr(i0->text, ==, "second question");
    g_assert_cmpstr(i1->text, ==, "second answer");
    g_assert_cmpint(i0->kind, ==, HISTORY_USER);
    g_assert_cmpint(i1->kind, ==, HISTORY_ASSISTANT);
    g_ptr_array_unref(batch1);

    GPtrArray *batch2 = ada_history_cursor_load(cur, 2);
    g_assert_cmpuint(batch2->len, ==, 2);
    i0 = g_ptr_array_index(batch2, 0);
    i1 = g_ptr_array_index(batch2, 1);
    g_assert_cmpstr(i0->text, ==, "first question");
    g_assert_cmpstr(i1->text, ==, "first answer");
    g_assert_true(ada_history_cursor_eof(cur));
    g_ptr_array_unref(batch2);

    GPtrArray *batch3 = ada_history_cursor_load(cur, 2);
    g_assert_cmpuint(batch3->len, ==, 0);
    g_ptr_array_unref(batch3);

    ada_history_cursor_free(cur);
    g_remove(path);
    g_free(path);
    g_rmdir(dir);
    g_free(dir);
}

static void test_long_line(void)
{
    GString *big = g_string_new(NULL);
    for (int i = 0; i < 20000; i++)
        g_string_append(big, "abcdefghij");
    GString *jsonl = g_string_new(NULL);
    append_line(jsonl,
        "{\"type\":\"session\",\"version\":3,\"id\":\"sid\",\"cwd\":\"/tmp\"}");
    append_line(jsonl,
        "{\"type\":\"message\",\"id\":\"a1\",\"parentId\":null,"
        "\"message\":{\"role\":\"assistant\",\"content\":[{\"type\":\"text\",\"text\":\"big\"}]}}");
    char *line = g_strdup_printf(
        "{\"type\":\"message\",\"id\":\"u2\",\"parentId\":\"a1\","
        "\"message\":{\"role\":\"user\",\"content\":\"%s\"}}", big->str);
    append_line(jsonl, line);
    g_free(line);
    g_string_free(big, TRUE);

    GError *err = NULL;
    char *dir = g_dir_make_tmp("ada-hist-long-XXXXXX", &err);
    g_assert_no_error(err);
    char *path = g_build_filename(dir, "l.jsonl", NULL);
    g_assert_true(g_file_set_contents(path, jsonl->str, (gssize)jsonl->len, &err));
    g_assert_no_error(err);
    g_string_free(jsonl, TRUE);

    AdaHistoryCursor *cur = ada_history_cursor_new(path);
    g_assert_nonnull(cur);
    GPtrArray *batch = ada_history_cursor_load(cur, 1);
    g_assert_cmpuint(batch->len, ==, 1);
    HistoryItem *item = g_ptr_array_index(batch, 0);
    g_assert_cmpint(item->kind, ==, HISTORY_USER);
    g_assert_cmpuint(strlen(item->text), ==, 200000);
    g_ptr_array_unref(batch);
    ada_history_cursor_free(cur);
    g_remove(path);
    g_free(path);
    g_rmdir(dir);
    g_free(dir);
}

static void test_tool_phases(void)
{
    ada_i18n_set_lang("zh");

    GString *jsonl = g_string_new(NULL);
    append_line(jsonl,
        "{\"type\":\"session\",\"version\":3,\"id\":\"sid\",\"cwd\":\"/tmp\"}");
    append_line(jsonl,
        "{\"type\":\"message\",\"id\":\"u1\",\"parentId\":null,"
        "\"message\":{\"role\":\"user\",\"content\":\"first\"}}");
    append_line(jsonl,
        "{\"type\":\"message\",\"id\":\"a1\",\"parentId\":\"u1\","
        "\"message\":{\"role\":\"assistant\",\"content\":["
        "{\"type\":\"toolCall\",\"name\":\"bash\",\"arguments\":{\"cmd\":\"ls\"}}]}}");
    append_line(jsonl,
        "{\"type\":\"message\",\"id\":\"t1\",\"parentId\":\"a1\","
        "\"message\":{\"role\":\"toolResult\",\"toolName\":\"bash\","
        "\"isError\":false,\"content\":\"out\"}}");
    append_line(jsonl,
        "{\"type\":\"message\",\"id\":\"a2\",\"parentId\":\"t1\","
        "\"message\":{\"role\":\"assistant\",\"content\":["
        "{\"type\":\"text\",\"text\":\"done\"}]}}");
    append_line(jsonl,
        "{\"type\":\"message\",\"id\":\"u2\",\"parentId\":\"a2\","
        "\"message\":{\"role\":\"user\",\"content\":\"second\"}}");
    append_line(jsonl,
        "{\"type\":\"message\",\"id\":\"a3\",\"parentId\":\"u2\","
        "\"message\":{\"role\":\"assistant\",\"content\":["
        "{\"type\":\"toolCall\",\"name\":\"read\",\"arguments\":{\"path\":\"/x\"}}]}}");
    append_line(jsonl,
        "{\"type\":\"message\",\"id\":\"t2\",\"parentId\":\"a3\","
        "\"message\":{\"role\":\"toolResult\",\"toolName\":\"read\","
        "\"isError\":true,\"content\":\"boom\"}}");
    append_line(jsonl,
        "{\"type\":\"message\",\"id\":\"a4\",\"parentId\":\"t2\","
        "\"message\":{\"role\":\"assistant\",\"content\":["
        "{\"type\":\"text\",\"text\":\"end\"}]}}");

    GError *err = NULL;
    char *dir = g_dir_make_tmp("ada-hist-tool-XXXXXX", &err);
    g_assert_no_error(err);
    char *path = g_build_filename(dir, "t.jsonl", NULL);
    g_assert_true(g_file_set_contents(path, jsonl->str, (gssize)jsonl->len, &err));
    g_assert_no_error(err);
    g_string_free(jsonl, TRUE);

    AdaHistoryCursor *cur = ada_history_cursor_new(path);
    g_assert_nonnull(cur);
    GPtrArray *batch = ada_history_cursor_load(cur, 20);
    g_assert_cmpuint(batch->len, ==, 8);

    HistoryItem *i;
    i = g_ptr_array_index(batch, 0);
    g_assert_cmpint(i->kind, ==, HISTORY_USER);
    g_assert_cmpstr(i->text, ==, "first");

    i = g_ptr_array_index(batch, 1);
    g_assert_cmpint(i->kind, ==, HISTORY_TOOL);
    g_assert_cmpint(i->tool_phase, ==, TOOL_PHASE_RUN);
    g_assert_cmpstr(i->text, ==, "bash {\"cmd\":\"ls\"}");

    i = g_ptr_array_index(batch, 2);
    g_assert_cmpint(i->kind, ==, HISTORY_TOOL);
    g_assert_cmpint(i->tool_phase, ==, TOOL_PHASE_RESULT);
    g_assert_cmpstr(i->text, ==, "bash 完成  out");

    i = g_ptr_array_index(batch, 3);
    g_assert_cmpint(i->kind, ==, HISTORY_ASSISTANT);
    g_assert_cmpstr(i->text, ==, "done");

    i = g_ptr_array_index(batch, 4);
    g_assert_cmpint(i->kind, ==, HISTORY_USER);
    g_assert_cmpstr(i->text, ==, "second");

    i = g_ptr_array_index(batch, 5);
    g_assert_cmpint(i->kind, ==, HISTORY_TOOL);
    g_assert_cmpint(i->tool_phase, ==, TOOL_PHASE_RUN);
    g_assert_cmpstr(i->text, ==, "read {\"path\":\"/x\"}");

    i = g_ptr_array_index(batch, 6);
    g_assert_cmpint(i->kind, ==, HISTORY_TOOL);
    g_assert_cmpint(i->tool_phase, ==, TOOL_PHASE_RESULT_ERROR);
    g_assert_cmpstr(i->text, ==, "read 失败  boom");

    i = g_ptr_array_index(batch, 7);
    g_assert_cmpint(i->kind, ==, HISTORY_ASSISTANT);
    g_assert_cmpstr(i->text, ==, "end");

    g_ptr_array_unref(batch);
    ada_history_cursor_free(cur);
    g_remove(path);
    g_free(path);
    g_rmdir(dir);
    g_free(dir);
}

int main(void)
{
    test_lazy_tail_and_branch();
    test_long_line();
    test_tool_phases();
    g_print("test_session_history: OK\n");
    return 0;
}
