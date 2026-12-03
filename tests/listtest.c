/*
 * List layout check: the marker line starts in the gutter, while wrapped
 * lines and subsequent paragraphs share the content indent.
 */

#include <gtk/gtk.h>

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

typedef void *(*ListLoadFn)(void *parent, char *file, int flags);

static gboolean iter_at_text(GtkTextBuffer *buffer, const char *needle,
                             GtkTextIter *out)
{
    GtkTextIter start;
    GtkTextIter end;
    gchar *all;
    const gchar *found;
    gboolean result = FALSE;

    gtk_text_buffer_get_bounds(buffer, &start, &end);
    all = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
    found = g_strstr_len(all, -1, needle);
    if (found != NULL) {
        gint offset = (gint)g_utf8_pointer_to_offset(all, found);
        gtk_text_buffer_get_iter_at_offset(buffer, out, offset);
        result = TRUE;
    }
    g_free(all);
    return result;
}

static gboolean tag_values_at_text(GtkTextView *view, const char *needle,
                                    int *left, int *indent)
{
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);
    GtkTextIter iter;
    GSList *tags;
    GSList *item;
    gboolean found = FALSE;

    if (!iter_at_text(buffer, needle, &iter)) {
        return FALSE;
    }
    tags = gtk_text_iter_get_tags(&iter);
    for (item = tags; item != NULL; item = item->next) {
        GtkTextTag *tag = GTK_TEXT_TAG(item->data);
        gint l = 0;
        gint i = 0;

        g_object_get(tag, "left-margin", &l, "indent", &i, NULL);
        if (l != 0 || i != 0) {
            *left = l;
            *indent = i;
            found = TRUE;
            break;
        }
    }
    g_slist_free(tags);
    return found;
}

static int text_x(GtkTextView *view, const char *needle)
{
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);
    GtkTextIter start;
    GtkTextIter end;
    gchar *all;
    const gchar *found;
    int x = -1;

    gtk_text_buffer_get_bounds(buffer, &start, &end);
    all = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
    found = g_strstr_len(all, -1, needle);
    if (found != NULL) {
        GtkTextIter iter;
        GdkRectangle rect;
        gint offset = (gint)g_utf8_pointer_to_offset(all, found);

        gtk_text_buffer_get_iter_at_offset(buffer, &iter, offset);
        gtk_text_view_get_iter_location(view, &iter, &rect);
        x = rect.x;
    }
    g_free(all);
    return x;
}

int main(int argc, char **argv)
{
    GtkWidget *window;
    GtkWidget *box;
    GtkWidget *scrolled;
    GtkWidget *view;
    void *library;
    ListLoadFn list_load;
    int marker_x;
    int first_left;
    int first_indent;
    int first_content;
    int paragraph_left;
    int paragraph_indent;
    int paragraph_content;

    if (argc < 3) {
        fprintf(stderr, "usage: %s <plugin.wlx> <file.md>\n", argv[0]);
        return 2;
    }

    gtk_init(&argc, &argv);

    library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (library == NULL) {
        fprintf(stderr, "listtest: dlopen: %s\n", dlerror());
        return 1;
    }
    list_load = (ListLoadFn)dlsym(library, "ListLoad");
    if (list_load == NULL) {
        fprintf(stderr, "listtest: ListLoad missing\n");
        dlclose(library);
        return 1;
    }

    window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_default_size(GTK_WINDOW(window), 900, 700);
    box = gtk_fixed_new();
    gtk_container_add(GTK_CONTAINER(window), box);
    gtk_widget_show_all(window);

    scrolled = list_load(box, argv[2], 0);
    if (scrolled == NULL) {
        fprintf(stderr, "listtest: ListLoad returned NULL\n");
        dlclose(library);
        return 1;
    }
    gtk_widget_set_usize(scrolled, 900, 700);
    while (gtk_events_pending()) {
        gtk_main_iteration();
    }

    view = g_object_get_data(G_OBJECT(scrolled), "md-view");
    if (view == NULL) {
        fprintf(stderr, "listtest: text view not found\n");
        dlclose(library);
        return 1;
    }

    marker_x = text_x(GTK_TEXT_VIEW(view), "\342\200\242");
    if (!tag_values_at_text(GTK_TEXT_VIEW(view), "Первый абзац",
                            &first_left, &first_indent) ||
        !tag_values_at_text(GTK_TEXT_VIEW(view), "Второй абзац",
                            &paragraph_left, &paragraph_indent)) {
        fprintf(stderr, "listtest: test lines not found\n");
        dlclose(library);
        return 1;
    }
    first_content = first_left - first_indent;
    paragraph_content = paragraph_left - paragraph_indent;

    printf("listtest: marker=%d first=%d/%d content=%d paragraph=%d/%d content=%d\n",
           marker_x, first_left, first_indent, first_content,
           paragraph_left, paragraph_indent, paragraph_content);

    if (marker_x < 0 || marker_x >= first_content) {
        fprintf(stderr, "listtest: marker is not in the gutter\n");
        dlclose(library);
        return 1;
    }
    if (first_indent >= 0) {
        fprintf(stderr, "listtest: first paragraph has no hanging indent\n");
        dlclose(library);
        return 1;
    }
    if (first_content != paragraph_content || paragraph_indent != 0) {
        fprintf(stderr, "listtest: content indents differ\n");
        dlclose(library);
        return 1;
    }

    printf("listtest: list hanging indent is consistent\n");
    dlclose(library);
    return 0;
}
