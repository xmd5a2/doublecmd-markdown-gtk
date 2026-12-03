/*
 * Checks Ctrl+wheel zoom in the WLX plugin without Double Commander:
 * loads the plugin, sends synthetic scroll events and verifies the base
 * font size, the clamp range and non-Ctrl wheel passthrough.
 */

#include <gtk/gtk.h>

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

typedef void *(*ListLoadFn)(void *parent, char *file, int flags);

typedef struct {
    int size;
    guint32 plugin_interface_version_low;
    guint32 plugin_interface_version_high;
    char default_ini_name[260];
} ListDefaultParamStruct;

typedef void (*ListSetDefaultParamsFn)(ListDefaultParamStruct *params);

static gint read_ini_zoom(const char *path)
{
    GKeyFile *key_file;
    GError *error = NULL;
    gint value = 0;

    if (path == NULL) {
        return 0;
    }
    key_file = g_key_file_new();
    if (g_key_file_load_from_file(key_file, path, G_KEY_FILE_NONE, NULL)) {
        value = g_key_file_get_integer(key_file, "markdown-gtk", "zoom",
                                       &error);
        if (error != NULL || value < 6 || value > 48) {
            value = 0;
        }
        g_clear_error(&error);
    }
    g_key_file_free(key_file);
    return value;
}

static gint font_points(GtkWidget *view)
{
    GtkStyle *style = gtk_widget_get_style(view);
    gint size;

    if (style == NULL || style->font_desc == NULL) {
        return -1;
    }
    size = pango_font_description_get_size(style->font_desc);
    return size > 0 ? (size + PANGO_SCALE / 2) / PANGO_SCALE : -1;
}

static void send_wheel(GtkWidget *view, GdkScrollDirection direction,
                       guint state)
{
    GdkEventScroll event;

    memset(&event, 0, sizeof(event));
    event.type = GDK_SCROLL;
    event.window = gtk_widget_get_window(view);
    event.send_event = TRUE;
    event.direction = direction;
    event.state = state;
    event.x = 20;
    event.y = 20;

    gtk_widget_event(view, (GdkEvent *)&event);
    while (gtk_events_pending()) {
        gtk_main_iteration();
    }
}

static void save_screenshot(GtkWidget *window, const char *path)
{
    GdkWindow *gdk_window = gtk_widget_get_window(window);
    GdkPixbuf *pixbuf;
    GError *error = NULL;
    int width;
    int height;

    if (path == NULL || gdk_window == NULL) {
        return;
    }
    width = gdk_window_get_width(gdk_window);
    height = gdk_window_get_height(gdk_window);
    pixbuf = gdk_pixbuf_get_from_drawable(NULL, gdk_window, NULL,
                                          0, 0, 0, 0, width, height);
    if (pixbuf == NULL) {
        return;
    }
    if (!gdk_pixbuf_save(pixbuf, path, "png", &error, NULL)) {
        fprintf(stderr, "zoomtest: save failed: %s\n", error->message);
        g_error_free(error);
    }
    g_object_unref(pixbuf);
}

int main(int argc, char **argv)
{
    GtkWidget *window;
    GtkWidget *box;
    GtkWidget *scrolled;
    GtkWidget *view;
    void *library;
    ListLoadFn list_load;
    ListSetDefaultParamsFn set_params = NULL;
    ListDefaultParamStruct params;
    const char *ini_path = argc > 4 ? argv[4] : NULL;
    int saved_before = 0;

    int base;
    int after_up;
    int after_plain;
    int after_down;
    int ok = 1;

    if (argc < 3) {
        fprintf(stderr, "usage: %s <plugin.wlx> <file.md> [out.png] [ini]\n",
                argv[0]);
        return 2;
    }

    gtk_init(&argc, &argv);

    library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (library == NULL) {
        fprintf(stderr, "zoomtest: dlopen: %s\n", dlerror());
        return 1;
    }
    list_load = (ListLoadFn)dlsym(library, "ListLoad");
    if (list_load == NULL) {
        fprintf(stderr, "zoomtest: ListLoad missing\n");
        dlclose(library);
        return 1;
    }

    set_params = (ListSetDefaultParamsFn)dlsym(library,
                                               "ListSetDefaultParams");
    saved_before = read_ini_zoom(ini_path);
    if (set_params != NULL && ini_path != NULL) {
        memset(&params, 0, sizeof(params));
        params.size = (int)sizeof(params);
        params.plugin_interface_version_high = 2;
        g_strlcpy(params.default_ini_name, ini_path,
                  sizeof(params.default_ini_name));
        set_params(&params);
    }

    window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_default_size(GTK_WINDOW(window), 900, 700);
    box = gtk_fixed_new();
    gtk_container_add(GTK_CONTAINER(window), box);
    gtk_widget_show_all(window);

    scrolled = list_load(box, argv[2], 0);
    if (scrolled == NULL) {
        fprintf(stderr, "zoomtest: ListLoad returned NULL\n");
        dlclose(library);
        return 1;
    }
    gtk_widget_set_usize(scrolled, 900, 700);
    while (gtk_events_pending()) {
        gtk_main_iteration();
    }

    view = g_object_get_data(G_OBJECT(scrolled), "md-view");
    if (view == NULL) {
        fprintf(stderr, "zoomtest: text view not found\n");
        dlclose(library);
        return 1;
    }

    base = font_points(view);
    printf("zoomtest: ini before=%d base=%d\n", saved_before, base);
    if (saved_before > 0 && base != saved_before) {
        fprintf(stderr, "zoomtest: saved zoom was not restored\n");
        ok = 0;
    }

    send_wheel(view, GDK_SCROLL_UP, GDK_CONTROL_MASK);
    send_wheel(view, GDK_SCROLL_UP, GDK_CONTROL_MASK);
    send_wheel(view, GDK_SCROLL_UP, GDK_CONTROL_MASK);
    after_up = font_points(view);
    save_screenshot(window, argc > 3 ? argv[3] : NULL);

    if (ini_path != NULL) {
        gint stored_up = read_ini_zoom(ini_path);
        printf("zoomtest: ini after up=%d\n", stored_up);
        if (stored_up != after_up) {
            fprintf(stderr, "zoomtest: zoom was not saved after Ctrl+wheel\n");
            ok = 0;
        }
    }

    send_wheel(view, GDK_SCROLL_UP, 0);
    send_wheel(view, GDK_SCROLL_UP, 0);
    after_plain = font_points(view);

    for (int i = 0; i < 20; i++) {
        send_wheel(view, GDK_SCROLL_DOWN, GDK_CONTROL_MASK);
    }
    after_down = font_points(view);

    printf("zoomtest: base=%d ctrl_up=%d plain=%d min=%d\n",
           base, after_up, after_plain, after_down);

    if (ini_path != NULL) {
        gint stored = read_ini_zoom(ini_path);
        printf("zoomtest: ini stored=%d\n", stored);
        if (stored != after_down) {
            fprintf(stderr, "zoomtest: zoom was not saved to ini\n");
            ok = 0;
        }
    }

    if (base <= 0 || after_up != base + 3) {
        fprintf(stderr, "zoomtest: Ctrl+wheel does not increase size\n");
        ok = 0;
    }
    if (after_plain != after_up) {
        fprintf(stderr, "zoomtest: plain wheel changed zoom\n");
        ok = 0;
    }
    if (after_down != 6) {
        fprintf(stderr, "zoomtest: lower clamp is not 6 pt\n");
        ok = 0;
    }

    dlclose(library);
    return ok ? 0 : 1;
}
