#ifndef ADA_CONFIG_H
#define ADA_CONFIG_H

#include <glib.h>

typedef struct {
    int font_size;          /* default 12, range 6..40 */
    int window_width;       /* default 1200 */
    int window_height;      /* default 800 */
    char *pi_command;       /* default "pi" */
    char *cwd;              /* optional; empty => inherit */
    char *model_provider;   /* optional last selected model */
    char *model_id;
    char *thinking_level;   /* optional */
    char *last_session_file;
    char *session_dir;      /* optional override; empty => pi default */
} AdaConfig;

void ada_config_init(AdaConfig *cfg);
void ada_config_load(AdaConfig *cfg);
gboolean ada_config_save(const AdaConfig *cfg);
void ada_config_clear(AdaConfig *cfg);

/* Path of the config file (owned by GLib, do not free). */
const char *ada_config_path(void);

#endif
