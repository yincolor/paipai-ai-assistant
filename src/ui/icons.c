#include "ui/icons.h"

#include <string.h>

gboolean ada_icons_is_dark(void)
{
    const char *gtk_theme = g_getenv("GTK_THEME");
    if (gtk_theme && g_strrstr(gtk_theme, "dark"))
        return TRUE;
    GtkSettings *settings = gtk_settings_get_default();
    if (settings) {
        gboolean prefer_dark = FALSE;
        g_object_get(settings, "gtk-application-prefer-dark-theme",
                     &prefer_dark, NULL);
        if (prefer_dark)
            return TRUE;
        char *theme_name = NULL;
        g_object_get(settings, "gtk-theme-name", &theme_name, NULL);
        if (theme_name) {
            gboolean dark = g_strrstr(theme_name, "dark") != NULL ||
                            g_strrstr(theme_name, "Dark") != NULL;
            g_free(theme_name);
            if (dark)
                return TRUE;
        }
    }
    return FALSE;
}

GtkWidget *ada_icon_new(const char *name, int size)
{
    const char *theme = ada_icons_is_dark() ? "dark" : "light";
    char *path = g_strdup_printf("/com/paipai/PaipaiAIAssistant/icons/%s/%s.svg",
                                 theme, name ? name : "info");
    GtkWidget *img = gtk_image_new_from_resource(path);
    if (gtk_image_get_storage_type(GTK_IMAGE(img)) == GTK_IMAGE_EMPTY) {
        g_object_unref(img);
        char *fallback = g_strdup_printf(
            "/com/paipai/PaipaiAIAssistant/icons/light/%s.svg",
            name ? name : "info");
        img = gtk_image_new_from_resource(fallback);
        g_free(fallback);
    }
    g_free(path);
    if (size > 0)
        gtk_image_set_pixel_size(GTK_IMAGE(img), size);
    return img;
}

GtkWidget *ada_icon_button_new(const char *icon_name, const char *tooltip)
{
    GtkWidget *btn = gtk_button_new();
    gtk_button_set_child(GTK_BUTTON(btn), ada_icon_new(icon_name, 18));
    gtk_widget_add_css_class(btn, "flat");
    if (tooltip)
        gtk_widget_set_tooltip_text(btn, tooltip);
    return btn;
}

GtkWidget *ada_icon_button_new_themed(const char *icon_name, const char *label,
                                      const char *tooltip)
{
    GtkWidget *btn = gtk_button_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    gtk_box_append(GTK_BOX(box), ada_icon_new(icon_name, 16));
    if (label && *label)
        gtk_box_append(GTK_BOX(box), gtk_label_new(label));
    gtk_button_set_child(GTK_BUTTON(btn), box);
    if (tooltip)
        gtk_widget_set_tooltip_text(btn, tooltip);
    return btn;
}
