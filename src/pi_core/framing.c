#include "pi_core/framing.h"

#include <string.h>
#include <stdint.h>

#define PI_FRAMING_ERROR (g_quark_from_static_string("pi-framing-error"))

static gboolean framer_reserve(PiFramer *f, size_t add)
{
    if (add > SIZE_MAX - f->len)
        return FALSE;
    size_t need = f->len + add;
    if (need <= f->cap)
        return TRUE;
    size_t cap = f->cap ? f->cap : 4096;
    while (cap < need) {
        if (cap > SIZE_MAX / 2) {
            cap = need;
            break;
        }
        cap *= 2;
    }
    /* Never grow far past what a single record can require. */
    size_t hard_cap = f->max_frame + 2;
    if (cap > hard_cap && hard_cap >= need)
        cap = hard_cap;
    char *nd = g_try_realloc(f->data, cap);
    if (!nd)
        return FALSE;
    f->data = nd;
    f->cap = cap;
    return TRUE;
}

void pi_framer_init(PiFramer *f, size_t max_frame)
{
    g_return_if_fail(f != NULL);
    memset(f, 0, sizeof(*f));
    f->max_frame = max_frame ? max_frame : PI_FRAME_DEFAULT_MAX;
}

void pi_framer_clear(PiFramer *f)
{
    if (!f)
        return;
    g_free(f->data);
    memset(f, 0, sizeof(*f));
}

gboolean pi_framer_push(PiFramer *f, const char *data, size_t len,
                        PiFrameCallback cb, gpointer user_data, GError **error)
{
    g_return_val_if_fail(f != NULL, FALSE);

    if (len > 0) {
        if (!framer_reserve(f, len)) {
            g_set_error(error, PI_FRAMING_ERROR, 1, "out of memory while buffering frame");
            f->len = 0;
            f->scan_pos = 0;
            return FALSE;
        }
        memcpy(f->data + f->len, data, len);
        f->len += len;
    }

    for (;;) {
        size_t remaining = f->len;
        const char *start = f->data;
        if (f->scan_pos > remaining)
            f->scan_pos = remaining;
        const char *nl = remaining > f->scan_pos
            ? memchr(start + f->scan_pos, '\n', remaining - f->scan_pos)
            : NULL;
        if (!nl) {
            f->scan_pos = f->len;
            if (f->len > f->max_frame) {
                g_set_error(error, PI_FRAMING_ERROR, 2,
                            "record exceeds maximum length of %zu bytes", f->max_frame);
                f->len = 0;
                f->scan_pos = 0;
                return FALSE;
            }
            break;
        }
        size_t rec_len = (size_t)(nl - start);
        if (rec_len > f->max_frame) {
            g_set_error(error, PI_FRAMING_ERROR, 2,
                        "record exceeds maximum length of %zu bytes", f->max_frame);
            f->len = 0;
            f->scan_pos = 0;
            return FALSE;
        }
        size_t line_len = rec_len;
        if (line_len > 0 && f->data[line_len - 1] == '\r')
            line_len--;
        if (line_len > 0 && cb)
            cb(f->data, line_len, user_data);

        size_t consumed = rec_len + 1;
        size_t left = f->len - consumed;
        if (left > 0)
            memmove(f->data, f->data + consumed, left);
        f->len = left;
        f->scan_pos = 0;
    }
    return TRUE;
}
