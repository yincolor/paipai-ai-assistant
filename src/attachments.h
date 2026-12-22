#ifndef ADA_ATTACHMENTS_H
#define ADA_ATTACHMENTS_H

#include <glib.h>

typedef struct {
    char *path;
    char *name;
    char *mime;
    char *base64;
    gsize bytes;
} AdaAttachment;

/* Loads and validates an image attachment (png/jpeg/webp/gif, <= 5 MiB). */
AdaAttachment *ada_attachment_load(const char *path, GError **error);
void ada_attachment_free(gpointer data);

gboolean ada_attachment_mime_allowed(const char *mime);

#endif
