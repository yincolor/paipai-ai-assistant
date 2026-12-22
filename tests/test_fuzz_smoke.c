#include "pi_core/framing.h"
#include "pi_core/protocol.h"

#include <string.h>

static gboolean dummy_write(const char *data, size_t len, gpointer user_data)
{
    (void)data;
    (void)len;
    (void)user_data;
    return TRUE;
}

static guint64 g_frames = 0;

static void count_frame(const char *line, size_t len, gpointer user_data)
{
    (void)line;
    g_assert_cmpuint(len, <=, 4096);
    (void)user_data;
    g_frames++;
}

int main(void)
{
    g_random_set_seed(0xADA2025u);
    PiProtocol *proto = pi_protocol_new(dummy_write, NULL);
    PiFramer framer;
    pi_framer_init(&framer, 4096);

    const char *alphabet = "{}[]\":,\\0123456789abcXYZ \n\r\t/.-_"
                           "\xe4\xbd\xa0\xe5\xa5\xbd\x00";

    for (guint iter = 0; iter < 4000; iter++) {
        guint len = (guint)g_random_int_range(0, 300);
        char buf[300];
        for (guint i = 0; i < len; i++) {
            guint idx = (guint)g_random_int_range(0, (gint32)strlen(alphabet));
            buf[i] = alphabet[idx];
        }
        GError *err = NULL;
        if (!pi_framer_push(&framer, buf, len, count_frame, NULL, &err)) {
            g_assert_nonnull(err);
            g_clear_error(&err);
        }
        /* Feed some random slices into JSON parser as well. */
        if (len > 0) {
            pi_protocol_handle_line(proto, buf, len);
        }
        /* Periodic newline ensures the framer drains and exercises boundaries. */
        if ((iter % 37) == 0) {
            const char nl = '\n';
            GError *e2 = NULL;
            if (!pi_framer_push(&framer, &nl, 1, count_frame, NULL, &e2))
                g_clear_error(&e2);
        }
    }
    pi_protocol_free(proto);
    pi_framer_clear(&framer);
    g_assert_cmpuint(g_frames, >, 0);
    g_print("test_fuzz_smoke: OK (%" G_GUINT64_FORMAT " frames)\n", g_frames);
    return 0;
}
