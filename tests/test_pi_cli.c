#include "pi_cli.h"

#include <glib.h>

typedef struct {
    GMainLoop *loop;
    gboolean called;
    gboolean success;
    int exit_status;
    char *out;
} Ctx;

static void done_cb(gboolean success, int exit_status, const char *out,
                    const char *err, const char *spawn_error, gpointer ud)
{
    (void)err;
    (void)spawn_error;
    Ctx *c = ud;
    c->called = TRUE;
    c->success = success;
    c->exit_status = exit_status;
    c->out = g_strdup(out);
    g_main_loop_quit(c->loop);
}

static void test_run_echo(void)
{
    Ctx c = { .loop = g_main_loop_new(NULL, FALSE) };
    const char *argv[] = { "/bin/echo", "hello-cli", NULL };
    g_assert_nonnull(ada_pi_cli_run("/tmp", argv, done_cb, &c));
    g_main_loop_run(c.loop);
    g_assert_true(c.called);
    g_assert_true(c.success);
    g_assert_cmpint(c.exit_status, ==, 0);
    g_assert_cmpstr(c.out, ==, "hello-cli\n");
    g_free(c.out);
    g_main_loop_unref(c.loop);
}

static void test_run_failure(void)
{
    Ctx c = { .loop = g_main_loop_new(NULL, FALSE) };
    const char *argv[] = { "/bin/sh", "-c", "echo bad >&2; exit 3", NULL };
    g_assert_nonnull(ada_pi_cli_run("/tmp", argv, done_cb, &c));
    g_main_loop_run(c.loop);
    g_assert_true(c.called);
    g_assert_false(c.success);
    g_assert_cmpint(c.exit_status, ==, 3);
    g_free(c.out);
    g_main_loop_unref(c.loop);
}

int main(void)
{
    test_run_echo();
    test_run_failure();
    g_print("test_pi_cli: OK\n");
    return 0;
}
