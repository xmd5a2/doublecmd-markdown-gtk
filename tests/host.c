/*
 * Minimal GTK2 host used by `make test`. It loads the built WLX plugin the
 * same way Double Commander does, parents the returned widget to a container
 * and saves a screenshot of the window.
 */

#include <gtk/gtk.h>

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

typedef void *(*ListLoadFn)(void *parent, char *file, int flags);

static const char *screenshot_path = "build/render.png";

static gboolean save_screenshot(gpointer data)
{
    GtkWidget *window = data;
    GdkWindow *gdk_window = gtk_widget_get_window(window);
    GdkPixbuf *pixbuf;
    GError *error = NULL;
    int width;
    int height;

    if (gdk_window == NULL) {
        fprintf(stderr, "host: no GdkWindow\n");
        gtk_main_quit();
        return FALSE;
    }

    width = gdk_window_get_width(gdk_window);
    height = gdk_window_get_height(gdk_window);
    pixbuf = gdk_pixbuf_get_from_drawable(NULL, gdk_window, NULL,
                                          0, 0, 0, 0, width, height);
    if (pixbuf == NULL) {
        fprintf(stderr, "host: screenshot failed\n");
        gtk_main_quit();
        return FALSE;
    }

    if (!gdk_pixbuf_save(pixbuf, screenshot_path, "png", &error, NULL)) {
        fprintf(stderr, "host: save failed: %s\n", error->message);
        g_error_free(error);
    }
    g_object_unref(pixbuf);
    gtk_main_quit();
    return FALSE;
}

int main(int argc, char **argv)
{
    GtkWidget *window;
    GtkWidget *box;
    void *library;
    ListLoadFn list_load;
    void *plugin_window;
    char *load_error;

    if (argc < 4) {
        fprintf(stderr, "usage: %s <plugin.wlx> <file.md> <out.png>\n", argv[0]);
        return 2;
    }

    gtk_init(&argc, &argv);

    library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (library == NULL) {
        fprintf(stderr, "host: dlopen: %s\n", dlerror());
        return 1;
    }
    dlerror();
    list_load = (ListLoadFn)dlsym(library, "ListLoad");
    load_error = dlerror();
    if (load_error != NULL || list_load == NULL) {
        fprintf(stderr, "host: ListLoad: %s\n",
                load_error != NULL ? load_error : "missing symbol");
        dlclose(library);
        return 1;
    }

    window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window), "Markdown GTK2 WLX");
    gtk_window_set_default_size(GTK_WINDOW(window), 900, 1200);
    g_signal_connect(window, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    box = gtk_fixed_new();
    gtk_container_add(GTK_CONTAINER(window), box);
    gtk_widget_show_all(window);

    plugin_window = list_load(box, argv[2], 0);
    if (plugin_window == NULL) {
        fprintf(stderr, "host: ListLoad returned NULL for %s\n", argv[2]);
        dlclose(library);
        return 1;
    }

    /* Double Commander resizes the plugin window this way on GTK2. */
    gtk_widget_set_uposition(GTK_WIDGET(plugin_window), 0, 0);
    gtk_widget_set_usize(GTK_WIDGET(plugin_window), 900, 1200);

    screenshot_path = argv[3];
    while (gtk_events_pending()) {
        gtk_main_iteration();
    }
    g_timeout_add(700, save_screenshot, window);
    gtk_main();

    dlclose(library);
    return 0;
}
