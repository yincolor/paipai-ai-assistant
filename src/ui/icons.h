#ifndef ADA_ICONS_H
#define ADA_ICONS_H

#include <gtk/gtk.h>

/* Returns a newly-created GtkImage displaying the named icon in the
 * appropriate light/dark variant. Icons are embedded as GResource. */
GtkWidget *ada_icon_new(const char *name, int size);

/* Flat icon button with tooltip (and optional accessible label). */
GtkWidget *ada_icon_button_new(const char *icon_name, const char *tooltip);
GtkWidget *ada_icon_button_new_themed(const char *icon_name, const char *label,
                                      const char *tooltip);

gboolean ada_icons_is_dark(void);

#endif
