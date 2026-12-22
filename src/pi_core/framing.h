#ifndef PI_FRAMING_H
#define PI_FRAMING_H

#include <glib.h>
#include <stddef.h>

/* Bounded JSONL framer: splits strictly on LF, strips optional trailing CR.
 * U+2028 / U+2029 are never treated as record boundaries. */

#define PI_FRAME_DEFAULT_MAX (64u * 1024u * 1024u)

typedef struct {
    char *data;
    size_t len;
    size_t cap;
    size_t scan_pos;   /* bytes already scanned for LF without finding one */
    size_t max_frame;  /* maximum accepted record length (excluding LF) */
} PiFramer;

/* Callback receives a non-NUL-terminated slice valid only during the call. */
typedef void (*PiFrameCallback)(const char *line, size_t len, gpointer user_data);

void pi_framer_init(PiFramer *f, size_t max_frame);
void pi_framer_clear(PiFramer *f);

/* Feed raw bytes. Calls cb once per complete record (empty records skipped).
 * On oversized record: returns FALSE, sets *error, and drops buffered data. */
gboolean pi_framer_push(PiFramer *f, const char *data, size_t len,
                        PiFrameCallback cb, gpointer user_data, GError **error);

#endif
