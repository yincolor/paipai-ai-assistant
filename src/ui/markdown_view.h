#ifndef ADA_MARKDOWN_VIEW_H
#define ADA_MARKDOWN_VIEW_H

#include <gtk/gtk.h>

/* Called when the user activates a link inside a rendered Markdown view.
 * Returns TRUE if the URI was handled. */
typedef gboolean (*MarkdownLinkActivate)(const char *uri, gpointer user_data);

/* Create a new view widget (a vertical GtkBox) rendering the given Markdown
 * text. Empty text produces an empty box. */
GtkWidget *markdown_view_new(const char *markdown,
                             MarkdownLinkActivate on_link,
                             gpointer user_data);

/* Re-render `view` (destroying and rebuilding its children) with new Markdown
 * text. `view` must be a widget returned by markdown_view_new(). */
void markdown_view_set_markdown(GtkWidget *view, const char *markdown,
                                MarkdownLinkActivate on_link,
                                gpointer user_data);

#endif /* ADA_MARKDOWN_VIEW_H */
