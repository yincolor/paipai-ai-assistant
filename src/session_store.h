#ifndef ADA_SESSION_STORE_H
#define ADA_SESSION_STORE_H

#include <glib.h>

typedef struct {
    char *path;
    char *id;
    char *name;
    char *cwd;
    char *preview;
    char *model;
    gint64 mtime;
    gint64 message_count;
} AdaSessionInfo;

void ada_session_info_free(gpointer data);

/* Default session root: $PI_CODING_AGENT_SESSION_DIR or
 * ~/.pi/agent/sessions. */
char *ada_sessions_default_dir(void);

/* Recursively scans *.jsonl under root (depth <= 2). Returned array is
 * sorted by modification time (newest first). Owns AdaSessionInfo*. */
GPtrArray *ada_sessions_scan(const char *root);

/* Display name: explicit session name, else preview, else id. */
char *ada_session_display_name(const AdaSessionInfo *info);

/* Returns TRUE if info matches case-insensitive needle (may be NULL/empty). */
gboolean ada_session_matches(const AdaSessionInfo *info, const char *needle);

gboolean ada_session_delete(const AdaSessionInfo *info);

#endif
