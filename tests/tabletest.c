/*
 * Regression check: the table rule must use the same monospaced metrics as
 * the header and body rows, otherwise its columns do not line up.
 */

#include <gtk/gtk.h>

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

typedef void *(*ListLoadFn)(void *parent, char *file, int flags);

static gboolean tag_is_monospace(GtkTextTag *tag)
{
    gchar *family = NULL;
    gboolean result = FALSE;

    g_object_get(tag, "family", &family, NULL);
    if (family != NULL) {
        result = strcmp(family, "Monospace") == 0;
        g_free(family);
    }
    return result;
}

static gboolean rule_is_monospace(GtkTextView *view)
{
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);
    GtkTextIter iter;

    gtk_text_buffer_get_start_iter(buffer, &iter);
    while (!gtk_text_iter_is_end(&iter)) {
        GtkTextIter line_end = iter;
        gchar *line;
        gboolean has_rule = FALSE;

        if (!gtk_text_iter_forward_line(&line_end)) {
            gtk_text_buffer_get_end_iter(buffer, &line_end);
        }
        line = gtk_text_buffer_get_text(buffer, &iter, &line_end, FALSE);
        if (strstr(line, "\342\224\200") != NULL &&
            strstr(line, "  ") != NULL) {
            const char *p;
            for (p = line; *p != '\0'; p = g_utf8_next_char(p)) {
                if (g_str_has_prefix(p, "\342\224\200")) {
                    has_rule = TRUE;
                    break;
                }
            }
        }
        g_free(line);

        if (has_rule) {
            GSList *tags;
            GSList *item;
            gboolean found = FALSE;

            tags = gtk_text_iter_get_tags(&iter);
            for (item = tags; item != NULL; item = item->next) {
                if (tag_is_monospace(GTK_TEXT_TAG(item->data))) {
                    found = TRUE;
                    break;
                }
            }
            g_slist_free(tags);
            return found;
        }
        iter = line_end;
    }
    return FALSE;
}

static gboolean line_has_background(GtkTextView *view, const char *needle)
{
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);
    GtkTextIter iter;

    gtk_text_buffer_get_start_iter(buffer, &iter);
    while (!gtk_text_iter_is_end(&iter)) {
        GtkTextIter line_end = iter;
        gchar *line;
        gboolean result = FALSE;

        if (!gtk_text_iter_forward_line(&line_end)) {
            gtk_text_buffer_get_end_iter(buffer, &line_end);
        }
        line = gtk_text_buffer_get_text(buffer, &iter, &line_end, FALSE);
        if (strstr(line, needle) != NULL) {
            GSList *tags = gtk_text_iter_get_tags(&iter);
            GSList *item;

            for (item = tags; item != NULL; item = item->next) {
                GtkTextTag *tag = GTK_TEXT_TAG(item->data);
                gboolean set = FALSE;

                if (g_object_class_find_property(G_OBJECT_GET_CLASS(tag),
                                                 "paragraph-background-set") !=
                    NULL) {
                    g_object_get(tag, "paragraph-background-set", &set, NULL);
                }
                if (!set && g_object_class_find_property(G_OBJECT_GET_CLASS(tag),
                                                         "background-set") != NULL) {
                    g_object_get(tag, "background-set", &set, NULL);
                }
                if (set) {
                    result = TRUE;
                    break;
                }
            }
            g_slist_free(tags);
            g_free(line);
            return result;
        }
        g_free(line);
        iter = line_end;
    }
    return FALSE;
}

int main(int argc, char **argv)
{
    GtkWidget *window;
    GtkWidget *box;
    GtkWidget *scrolled;
    GtkWidget *view;
    void *library;
    ListLoadFn list_load;

    if (argc < 3) {
        fprintf(stderr, "usage: %s <plugin.wlx> <file.md>\n", argv[0]);
        return 2;
    }

    gtk_init(&argc, &argv);

    library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (library == NULL) {
        fprintf(stderr, "tabletest: dlopen: %s\n", dlerror());
        return 1;
    }
    list_load = (ListLoadFn)dlsym(library, "ListLoad");
    if (list_load == NULL) {
        fprintf(stderr, "tabletest: ListLoad missing\n");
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
        fprintf(stderr, "tabletest: ListLoad returned NULL\n");
        dlclose(library);
        return 1;
    }
    gtk_widget_set_usize(scrolled, 900, 700);
    while (gtk_events_pending()) {
        gtk_main_iteration();
    }

    view = g_object_get_data(G_OBJECT(scrolled), "md-view");
    if (view == NULL) {
        fprintf(stderr, "tabletest: text view not found\n");
        dlclose(library);
        return 1;
    }

    if (!rule_is_monospace(GTK_TEXT_VIEW(view))) {
        fprintf(stderr, "tabletest: table rule is not monospaced\n");
        dlclose(library);
        return 1;
    }

    if (argc > 3) {
        if (!line_has_background(GTK_TEXT_VIEW(view), argv[3])) {
            fprintf(stderr, "tabletest: block after table has no background\n");
            dlclose(library);
            return 1;
        }
        printf("tabletest: block after table is rendered as an HTML block\n");
    }

    printf("tabletest: table rule uses monospace metrics\n");
    dlclose(library);
    return 0;
}
