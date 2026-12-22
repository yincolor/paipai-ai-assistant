#include "attachments.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

static void test_load_and_validate(void)
{
    GError *err = NULL;
    char *tmp = g_dir_make_tmp("ada-attach-test-XXXXXX", &err);
    g_assert_no_error(err);
    char *png = g_build_filename(tmp, "pixel.png", NULL);
    const guchar png_bytes[] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a,
                                 0x00, 0x01, 0x02, 0x03 };
    g_assert_true(g_file_set_contents(png, (const char *)png_bytes,
                                      sizeof(png_bytes), &err));
    g_assert_no_error(err);
    AdaAttachment *att = ada_attachment_load(png, &err);
    g_assert_no_error(err);
    g_assert_nonnull(att);
    g_assert_cmpstr(att->mime, ==, "image/png");
    g_assert_cmpstr(att->name, ==, "pixel.png");
    gsize decoded_len = 0;
    guchar *decoded = g_base64_decode(att->base64, &decoded_len);
    g_assert_cmpuint(decoded_len, ==, sizeof(png_bytes));
    g_assert_cmpmem(decoded, decoded_len, png_bytes, sizeof(png_bytes));
    g_free(decoded);
    ada_attachment_free(att);

    char *txt = g_build_filename(tmp, "note.txt", NULL);
    g_assert_true(g_file_set_contents(txt, "hello", -1, NULL));
    err = NULL;
    AdaAttachment *bad = ada_attachment_load(txt, &err);
    g_assert_null(bad);
    g_assert_nonnull(err);
    g_clear_error(&err);

    g_remove(png);
    g_remove(txt);
    g_rmdir(tmp);
    g_free(png);
    g_free(txt);
    g_free(tmp);
    g_assert_false(ada_attachment_mime_allowed("application/pdf"));
    g_assert_true(ada_attachment_mime_allowed("image/jpeg"));
}

int main(void)
{
    test_load_and_validate();
    g_print("test_attachments: OK\n");
    return 0;
}
