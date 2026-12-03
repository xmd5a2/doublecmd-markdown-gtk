#ifndef MD_RENDER_H
#define MD_RENDER_H

#include <gtk/gtk.h>

/* Renders UTF-8 Markdown into the text view's buffer. */
void md_render(GtkTextView *view, const char *text, gsize len);

#endif
