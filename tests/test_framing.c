#include "pi_core/framing.h"

#include <glib.h>
#include <string.h>

typedef struct {
    GPtrArray *lines;
} Collector;

static void collect(const char *line, size_t len, gpointer user_data)
{
    Collector *c = user_data;
    g_ptr_array_add(c->lines, g_strndup(line, len));
}

static void test_basic_and_split(void)
{
    PiFramer f;
    pi_framer_init(&f, 1024);
    Collector c = {g_ptr_array_new_with_free_func(g_free)};
    GError *err = NULL;

    g_assert_true(pi_framer_push(&f, "{\"a\":1}\n{\"b\":", 13, collect, &c, &err));
    g_assert_no_error(err);
    g_assert_cmpuint(c.lines->len, ==, 1);
    g_assert_cmpstr(g_ptr_array_index(c.lines, 0), ==, "{\"a\":1}");

    g_assert_true(pi_framer_push(&f, "2}\n", 3, collect, &c, &err));
    g_assert_cmpuint(c.lines->len, ==, 2);
    g_assert_cmpstr(g_ptr_array_index(c.lines, 1), ==, "{\"b\":2}");

    pi_framer_clear(&f);
    g_ptr_array_free(c.lines, TRUE);
}

static void test_lf_only_and_crlf(void)
{
    PiFramer f;
    pi_framer_init(&f, 4096);
    Collector c = {g_ptr_array_new_with_free_func(g_free)};
    GError *err = NULL;

    /* U+2028 and U+2029 inside a JSON string must not split records.
     * CRLF line endings strip the optional CR. */
    const char *input = "{\"t\":\"a\xe2\x80\xa8" "b\xe2\x80\xa9" "c\"}\r\n\r\n";
    g_assert_true(pi_framer_push(&f, input, strlen(input), collect, &c, &err));
    g_assert_no_error(err);
    g_assert_cmpuint(c.lines->len, ==, 1);
    g_assert_cmpstr(g_ptr_array_index(c.lines, 0), ==,
                    "{\"t\":\"a\xe2\x80\xa8" "b\xe2\x80\xa9" "c\"}");
    g_assert_cmpuint(f.len, ==, 0);

    pi_framer_clear(&f);
    g_ptr_array_free(c.lines, TRUE);
}

static void test_multiple_frames_one_push(void)
{
    PiFramer f;
    pi_framer_init(&f, 1024);
    Collector c = {g_ptr_array_new_with_free_func(g_free)};
    GError *err = NULL;
    const char *input = "1\n2\n3\n4";
    g_assert_true(pi_framer_push(&f, input, strlen(input), collect, &c, &err));
    g_assert_cmpuint(c.lines->len, ==, 3);
    g_assert_cmpstr(g_ptr_array_index(c.lines, 0), ==, "1");
    g_assert_cmpstr(g_ptr_array_index(c.lines, 2), ==, "3");
    g_assert_cmpuint(f.len, ==, 1);
    pi_framer_clear(&f);
    g_ptr_array_free(c.lines, TRUE);
}

static void test_oversize_and_recovery(void)
{
    PiFramer f;
    pi_framer_init(&f, 8);
    Collector c = {g_ptr_array_new_with_free_func(g_free)};
    GError *err = NULL;

    g_assert_false(pi_framer_push(&f, "123456789", 9, collect, &c, &err));
    g_assert_nonnull(err);
    g_assert_cmpuint(c.lines->len, ==, 0);
    g_clear_error(&err);
    g_assert_cmpuint(f.len, ==, 0);

    /* Framer recovers after an oversize record. */
    g_assert_true(pi_framer_push(&f, "ok\n", 3, collect, &c, &err));
    g_assert_no_error(err);
    g_assert_cmpuint(c.lines->len, ==, 1);
    g_assert_cmpstr(g_ptr_array_index(c.lines, 0), ==, "ok");

    /* Oversize complete record is also rejected. */
    g_assert_false(pi_framer_push(&f, "123456789\n", 10, collect, &c, &err));
    g_assert_nonnull(err);
    g_clear_error(&err);

    /* Exactly max_frame is accepted. */
    g_assert_true(pi_framer_push(&f, "12345678\n", 9, collect, &c, &err));
    g_assert_no_error(err);
    g_assert_cmpuint(c.lines->len, ==, 2);
    g_assert_cmpstr(g_ptr_array_index(c.lines, 1), ==, "12345678");

    pi_framer_clear(&f);
    g_ptr_array_free(c.lines, TRUE);
}

typedef struct {
    char buf[64];
    size_t len;
    int calls;
} RawCollector;

static void collect_raw(const char *line, size_t len, gpointer user_data)
{
    RawCollector *c = user_data;
    c->calls++;
    g_assert_cmpuint(len, <=, sizeof(c->buf));
    memcpy(c->buf, line, len);
    c->len = len;
}

static void test_embedded_nul_preserved(void)
{
    PiFramer f;
    pi_framer_init(&f, 64);
    RawCollector c = {0};
    GError *err = NULL;
    const char raw[] = {'a', '\0', 'b', '\n'};
    g_assert_true(pi_framer_push(&f, raw, sizeof(raw), collect_raw, &c, &err));
    g_assert_cmpint(c.calls, ==, 1);
    g_assert_cmpuint(c.len, ==, 3);
    g_assert_cmpmem(c.buf, 3, raw, 3);
    pi_framer_clear(&f);
}

int main(void)
{
    test_basic_and_split();
    test_lf_only_and_crlf();
    test_multiple_frames_one_push();
    test_oversize_and_recovery();
    test_embedded_nul_preserved();
    g_print("test_framing: OK\n");
    return 0;
}
