#include "config.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

static void test_defaults(void)
{
    AdaConfig cfg;
    ada_config_init(&cfg);
    g_assert_cmpint(cfg.font_size, ==, 12);
    g_assert_cmpint(cfg.window_width, ==, 1200);
    g_assert_cmpint(cfg.window_height, ==, 800);
    g_assert_cmpstr(cfg.pi_command, ==, "pi");
    g_assert_nonnull(cfg.cwd);
    g_assert_nonnull(cfg.model_provider);
    g_assert_nonnull(cfg.model_id);
    g_assert_nonnull(cfg.thinking_level);
    g_assert_nonnull(cfg.last_session_file);
    ada_config_clear(&cfg);
}

static void test_save_load_roundtrip(void)
{
    AdaConfig cfg;
    ada_config_init(&cfg);
    cfg.font_size = 18;
    cfg.window_width = 1440;
    cfg.window_height = 900;
    g_free(cfg.pi_command);
    cfg.pi_command = g_strdup("/opt/pi/bin/pi");
    g_free(cfg.cwd);
    cfg.cwd = g_strdup("/tmp");
    g_free(cfg.model_provider);
    cfg.model_provider = g_strdup("fake2");
    g_free(cfg.model_id);
    cfg.model_id = g_strdup("fake-model-b");
    g_free(cfg.thinking_level);
    cfg.thinking_level = g_strdup("high");
    g_free(cfg.last_session_file);
    cfg.last_session_file = g_strdup("/tmp/session.jsonl");
    g_free(cfg.session_dir);
    cfg.session_dir = g_strdup("/tmp/sessions");
    g_assert_true(ada_config_save(&cfg));
    ada_config_clear(&cfg);

    AdaConfig loaded;
    ada_config_init(&loaded);
    ada_config_load(&loaded);
    g_assert_cmpint(loaded.font_size, ==, 18);
    g_assert_cmpint(loaded.window_width, ==, 1440);
    g_assert_cmpint(loaded.window_height, ==, 900);
    g_assert_cmpstr(loaded.pi_command, ==, "/opt/pi/bin/pi");
    g_assert_cmpstr(loaded.cwd, ==, "/tmp");
    g_assert_cmpstr(loaded.model_provider, ==, "fake2");
    g_assert_cmpstr(loaded.model_id, ==, "fake-model-b");
    g_assert_cmpstr(loaded.thinking_level, ==, "high");
    g_assert_cmpstr(loaded.last_session_file, ==, "/tmp/session.jsonl");
    g_assert_cmpstr(loaded.session_dir, ==, "/tmp/sessions");
    ada_config_clear(&loaded);
}

static void test_invalid_values_ignored(void)
{
    const char *path = ada_config_path();
    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    const char *bad =
        "[general]\nfont_size=999\nwindow_width=1\nwindow_height=1\n"
        "pi_command=\n[not-valid\n";
    g_assert_true(g_file_set_contents(path, bad, -1, NULL));

    AdaConfig cfg;
    ada_config_init(&cfg);
    ada_config_load(&cfg);
    /* Invalid keyfile: load fails, defaults preserved. */
    g_assert_cmpint(cfg.font_size, ==, 12);
    g_assert_cmpint(cfg.window_width, ==, 1200);
    g_assert_cmpint(cfg.window_height, ==, 800);
    g_assert_cmpstr(cfg.pi_command, ==, "pi");
    ada_config_clear(&cfg);
}

int main(void)
{
    GError *err = NULL;
    char *tmp = g_dir_make_tmp("ada-config-test-XXXXXX", &err);
    g_assert_no_error(err);
    g_assert_nonnull(tmp);
    g_setenv("XDG_CONFIG_HOME", tmp, TRUE);

    test_defaults();
    test_save_load_roundtrip();
    test_invalid_values_ignored();

    const char *path = ada_config_path();
    g_remove(path);
    char *dir = g_path_get_dirname(path);
    g_rmdir(dir);
    g_free(dir);
    g_rmdir(tmp);
    g_free(tmp);
    g_print("test_config: OK\n");
    return 0;
}
