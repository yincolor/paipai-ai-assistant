#include "attachments.h"
#include "i18n.h"

#include <string.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <sys/stat.h>

#define ADA_ATTACHMENT_MAX_BYTES (5u * 1024u * 1024u)

gboolean ada_attachment_mime_allowed(const char *mime)
{
    if (!mime)
        return FALSE;
    return g_strcmp0(mime, "image/png") == 0 ||
           g_strcmp0(mime, "image/jpeg") == 0 ||
           g_strcmp0(mime, "image/webp") == 0 ||
           g_strcmp0(mime, "image/gif") == 0;
}

static const char *normalize_mime(const char *raw)
{
    if (!raw)
        return NULL;
    if (g_strcmp0(raw, "image/jpg") == 0)
        return "image/jpeg";
    return raw;
}

AdaAttachment *ada_attachment_load(const char *path, GError **error)
{
    if (!path || !*path) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                    tr("无效的附件路径"));
        return NULL;
    }
    GStatBuf st;
    if (g_stat(path, &st) != 0) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT,
                    tr("无法读取附件：%s"), path);
        return NULL;
    }
    if (st.st_size <= 0 || (guint64)st.st_size > ADA_ATTACHMENT_MAX_BYTES) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                    tr("图片过大（最大 5 MiB）：%s"), path);
        return NULL;
    }
    char *data = NULL;
    gsize len = 0;
    if (!g_file_get_contents(path, &data, &len, error))
        return NULL;
    gboolean uncertain = FALSE;
    char *ctype = g_content_type_guess(path, (const guchar *)data, len,
                                       &uncertain);
    const char *mime = normalize_mime(ctype);
    if (!ada_attachment_mime_allowed(mime)) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                    tr("仅支持 PNG/JPEG/WebP/GIF 图片：%s"),
                    path);
        g_free(ctype);
        g_free(data);
        return NULL;
    }
    AdaAttachment *att = g_new0(AdaAttachment, 1);
    att->path = g_strdup(path);
    att->name = g_path_get_basename(path);
    att->mime = g_strdup(mime);
    att->bytes = len;
    att->base64 = g_base64_encode((const guchar *)data, len);
    g_free(ctype);
    g_free(data);
    return att;
}

void ada_attachment_free(gpointer data)
{
    AdaAttachment *att = data;
    if (!att)
        return;
    g_free(att->path);
    g_free(att->name);
    g_free(att->mime);
    g_free(att->base64);
    g_free(att);
}
