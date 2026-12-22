#include "config.h"

#include <glib/gstdio.h>

const char *ada_config_path(void)
{
    static char *path = NULL;
    if (!path) {
        char *dir = g_build_filename(g_get_user_config_dir(),
                                     "paipai-ai-assistant", NULL);
        path = g_build_filename(dir, "config.ini", NULL);
        g_free(dir);
    }
    return path;
}

static void set_string(char **dst, const char *src)
{
    g_free(*dst);
    *dst = src ? g_strdup(src) : NULL;
}

void ada_config_init(AdaConfig *cfg)
{
    if (!cfg)
        return;
    cfg->font_size = 12;
    cfg->window_width = 1200;
    cfg->window_height = 800;
    cfg->pi_command = g_strdup("pi");
    cfg->cwd = g_strdup("");
    cfg->model_provider = g_strdup("");
    cfg->model_id = g_strdup("");
    cfg->thinking_level = g_strdup("");
    cfg->last_session_file = g_strdup("");
    cfg->session_dir = g_strdup("");
}

void ada_config_clear(AdaConfig *cfg)
{
    if (!cfg)
        return;
    g_free(cfg->pi_command);
    g_free(cfg->cwd);
    g_free(cfg->model_provider);
    g_free(cfg->model_id);
    g_free(cfg->thinking_level);
    g_free(cfg->last_session_file);
    g_free(cfg->session_dir);
    cfg->pi_command = NULL;
    cfg->cwd = NULL;
    cfg->model_provider = NULL;
    cfg->model_id = NULL;
    cfg->thinking_level = NULL;
    cfg->last_session_file = NULL;
    cfg->session_dir = NULL;
}

void ada_config_load(AdaConfig *cfg)
{
    if (!cfg)
        return;
    GKeyFile *kf = g_key_file_new();
    GError *err = NULL;
    if (!g_key_file_load_from_file(kf, ada_config_path(), G_KEY_FILE_NONE, &err)) {
        g_clear_error(&err);
        g_key_file_free(kf);
        return;
    }
    if (g_key_file_has_key(kf, "general", "font_size", NULL)) {
        int v = g_key_file_get_integer(kf, "general", "font_size", NULL);
        if (v >= 6 && v <= 40)
            cfg->font_size = v;
    }
    if (g_key_file_has_key(kf, "general", "window_width", NULL)) {
        int v = g_key_file_get_integer(kf, "general", "window_width", NULL);
        if (v >= 400 && v <= 10000)
            cfg->window_width = v;
    }
    if (g_key_file_has_key(kf, "general", "window_height", NULL)) {
        int v = g_key_file_get_integer(kf, "general", "window_height", NULL);
        if (v >= 300 && v <= 10000)
            cfg->window_height = v;
    }
    char *s;
    if ((s = g_key_file_get_string(kf, "general", "pi_command", NULL))) {
        if (*s)
            set_string(&cfg->pi_command, s);
        g_free(s);
    }
    if ((s = g_key_file_get_string(kf, "general", "cwd", NULL))) {
        set_string(&cfg->cwd, s);
        g_free(s);
    }
    if ((s = g_key_file_get_string(kf, "session", "model_provider", NULL))) {
        set_string(&cfg->model_provider, s);
        g_free(s);
    }
    if ((s = g_key_file_get_string(kf, "session", "model_id", NULL))) {
        set_string(&cfg->model_id, s);
        g_free(s);
    }
    if ((s = g_key_file_get_string(kf, "session", "thinking_level", NULL))) {
        set_string(&cfg->thinking_level, s);
        g_free(s);
    }
    if ((s = g_key_file_get_string(kf, "session", "last_session_file", NULL))) {
        set_string(&cfg->last_session_file, s);
        g_free(s);
    }
    if ((s = g_key_file_get_string(kf, "session", "session_dir", NULL))) {
        set_string(&cfg->session_dir, s);
        g_free(s);
    }
    g_key_file_free(kf);
}

gboolean ada_config_save(const AdaConfig *cfg)
{
    if (!cfg)
        return FALSE;
    GKeyFile *kf = g_key_file_new();
    g_key_file_set_integer(kf, "general", "font_size", cfg->font_size);
    g_key_file_set_integer(kf, "general", "window_width", cfg->window_width);
    g_key_file_set_integer(kf, "general", "window_height", cfg->window_height);
    g_key_file_set_string(kf, "general", "pi_command",
                          cfg->pi_command ? cfg->pi_command : "pi");
    g_key_file_set_string(kf, "general", "cwd", cfg->cwd ? cfg->cwd : "");
    g_key_file_set_string(kf, "session", "model_provider",
                          cfg->model_provider ? cfg->model_provider : "");
    g_key_file_set_string(kf, "session", "model_id",
                          cfg->model_id ? cfg->model_id : "");
    g_key_file_set_string(kf, "session", "thinking_level",
                          cfg->thinking_level ? cfg->thinking_level : "");
    g_key_file_set_string(kf, "session", "last_session_file",
                          cfg->last_session_file ? cfg->last_session_file : "");
    g_key_file_set_string(kf, "session", "session_dir",
                          cfg->session_dir ? cfg->session_dir : "");

    const char *path = ada_config_path();
    char *dir = g_path_get_dirname(path);
    if (g_mkdir_with_parents(dir, 0700) < 0) {
        g_free(dir);
        g_key_file_free(kf);
        return FALSE;
    }
    g_free(dir);
    GError *err = NULL;
    gboolean ok = g_key_file_save_to_file(kf, path, &err);
    if (!ok) {
        g_warning("failed to save config: %s",
                  err ? err->message : "unknown error");
        g_clear_error(&err);
    }
    g_key_file_free(kf);
    return ok;
}
