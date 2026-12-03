/*
 * WLX (lister) plugin for GTK2 builds of Double Commander.
 *
 * On Linux Double Commander passes the host's GtkWidget as the WLX window
 * handle, so the plugin creates a GTK widget, parents it to that handle and
 * returns it to the caller. Everything stays inside the host process and its
 * GTK main loop.
 */

#define _GNU_SOURCE

#include <gtk/gtk.h>

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "markdown.h"

#define MAX_PREVIEW_BYTES (1u * 1024u * 1024u)
#define DETECT_STRING "EXT=\"MD\" | EXT=\"MARKDOWN\" | EXT=\"MDOWN\""

#define LISTPLUGIN_OK 0
#define LISTPLUGIN_ERROR 1

#define lc_copy 1
#define lc_selectall 3

#define lcs_matchcase 2

#define ZOOM_MIN_POINTS 6
#define ZOOM_MAX_POINTS 48

#define EXPORT __attribute__((visibility("default")))

/* Kept for the lifetime of the DC process so the chosen size survives file switches. */
static gint zoom_points = 0;
static gchar *settings_path = NULL;

/* Matches the WLX SDK ListDefaultParamStruct (MAX_PATH is 260). */
typedef struct {
    int size;
    guint32 plugin_interface_version_low;
    guint32 plugin_interface_version_high;
    char default_ini_name[260];
} ListDefaultParamStruct;

static void load_zoom_setting(void)
{
    GKeyFile *key_file;
    GError *error = NULL;
    gint value;

    if (settings_path == NULL) {
        return;
    }
    key_file = g_key_file_new();
    if (g_key_file_load_from_file(key_file, settings_path, G_KEY_FILE_NONE, NULL)) {
        value = g_key_file_get_integer(key_file, "markdown-gtk", "zoom",
                                       &error);
        if (error == NULL && value >= ZOOM_MIN_POINTS &&
            value <= ZOOM_MAX_POINTS) {
            zoom_points = value;
        }
        g_clear_error(&error);
    }
    g_key_file_free(key_file);
}

static void save_zoom_setting(void)
{
    GKeyFile *key_file;
    GError *error = NULL;

    if (settings_path == NULL || zoom_points <= 0) {
        return;
    }
    key_file = g_key_file_new();
    g_key_file_load_from_file(key_file, settings_path,
                              G_KEY_FILE_KEEP_COMMENTS |
                                  G_KEY_FILE_KEEP_TRANSLATIONS,
                              NULL);
    g_key_file_set_integer(key_file, "markdown-gtk", "zoom", zoom_points);
    if (!g_key_file_save_to_file(key_file, settings_path, &error)) {
        g_clear_error(&error);
    }
    g_key_file_free(key_file);
}

EXPORT void ListSetDefaultParams(ListDefaultParamStruct *params)
{
    gsize length;

    if (params == NULL) {
        return;
    }
    length = strnlen(params->default_ini_name,
                     sizeof(params->default_ini_name));
    if (length == 0) {
        return;
    }
    g_free(settings_path);
    settings_path = g_strndup(params->default_ini_name, length);
    load_zoom_setting();
}

static char *read_markdown_file(const char *path, gsize *out_len)
{
    struct stat st;
    char *buffer;
    gsize total = 0;
    int fd;

    fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        return NULL;
    }
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
        (guint64)st.st_size > MAX_PREVIEW_BYTES) {
        close(fd);
        return NULL;
    }

    buffer = g_malloc(MAX_PREVIEW_BYTES + 1);
    while (total <= MAX_PREVIEW_BYTES) {
        ssize_t got = read(fd, buffer + total,
                           MAX_PREVIEW_BYTES + 1 - total);
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            g_free(buffer);
            close(fd);
            return NULL;
        }
        if (got == 0) {
            break;
        }
        total += (gsize)got;
    }
    close(fd);

    if (total > MAX_PREVIEW_BYTES) {
        g_free(buffer);
        return NULL;
    }
    buffer[total] = '\0';

    if (total >= 3 && (unsigned char)buffer[0] == 0xef &&
        (unsigned char)buffer[1] == 0xbb &&
        (unsigned char)buffer[2] == 0xbf) {
        memmove(buffer, buffer + 3, total - 3 + 1);
        total -= 3;
    }

    if (!g_utf8_validate(buffer, (gssize)total, NULL)) {
        gchar *fixed = g_utf8_make_valid(buffer, (gssize)total);
        g_free(buffer);
        buffer = fixed;
        total = strlen(fixed);
    }

    *out_len = total;
    return buffer;
}

static gboolean focus_text_view(GtkWidget *widget, GdkEventFocus *event,
                                gpointer user_data)
{
    (void)widget;
    (void)event;
    gtk_widget_grab_focus(GTK_WIDGET(user_data));
    return TRUE;
}

static void map_focus_text_view(GtkWidget *widget, gpointer user_data)
{
    (void)widget;
    gtk_widget_grab_focus(GTK_WIDGET(user_data));
}

static gint current_font_points(GtkWidget *widget)
{
    GtkStyle *style = gtk_widget_get_style(widget);
    gint size;

    if (style == NULL || style->font_desc == NULL) {
        return 10;
    }
    size = pango_font_description_get_size(style->font_desc);
    if (size <= 0) {
        return 10;
    }
    return (size + PANGO_SCALE / 2) / PANGO_SCALE;
}

static void apply_zoom(GtkTextView *view, gint points)
{
    GtkStyle *style = gtk_widget_get_style(GTK_WIDGET(view));
    PangoFontDescription *desc;

    if (style == NULL || style->font_desc == NULL) {
        return;
    }
    desc = pango_font_description_copy(style->font_desc);
    pango_font_description_set_size(desc, points * PANGO_SCALE);
    gtk_widget_modify_font(GTK_WIDGET(view), desc);
    pango_font_description_free(desc);
    zoom_points = points;
}

static gboolean zoom_on_scroll(GtkWidget *widget, GdkEventScroll *event,
                               gpointer user_data)
{
    GtkTextView *view = GTK_TEXT_VIEW(user_data);
    GtkTextIter top;
    gint current;
    gint next;
    gint x = 0;
    gint y = 0;

    (void)widget;

    if ((event->state & GDK_CONTROL_MASK) == 0) {
        return FALSE;
    }
    if (event->direction != GDK_SCROLL_UP &&
        event->direction != GDK_SCROLL_DOWN) {
        return FALSE;
    }

    current = zoom_points > 0 ? zoom_points
                              : current_font_points(GTK_WIDGET(view));
    next = current + (event->direction == GDK_SCROLL_UP ? 1 : -1);
    if (next < ZOOM_MIN_POINTS) {
        next = ZOOM_MIN_POINTS;
    } else if (next > ZOOM_MAX_POINTS) {
        next = ZOOM_MAX_POINTS;
    }

    if (next != current) {
        gtk_text_view_window_to_buffer_coords(view, GTK_TEXT_WINDOW_WIDGET,
                                              0, 0, &x, &y);
        gtk_text_view_get_iter_at_location(view, &top, x, y);
        apply_zoom(view, next);
        save_zoom_setting();
        gtk_text_view_scroll_to_iter(view, &top, 0.0, TRUE, 0.0, 0.0);
    }
    return TRUE;
}

EXPORT void *ListLoad(void *parent, char *file_to_load, int show_flags)
{
    GtkWidget *scrolled;
    GtkWidget *view;
    char *text;
    gsize length;

    (void)show_flags;

    if (parent == NULL || file_to_load == NULL ||
        !GTK_IS_CONTAINER(parent)) {
        return NULL;
    }

    text = read_markdown_file(file_to_load, &length);
    if (text == NULL) {
        return NULL;
    }

    scrolled = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled),
                                   GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(scrolled),
                                        GTK_SHADOW_NONE);

    view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(view), 12);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(view), 12);
    gtk_text_view_set_pixels_above_lines(GTK_TEXT_VIEW(view), 4);
    gtk_text_view_set_pixels_below_lines(GTK_TEXT_VIEW(view), 4);

    gtk_container_add(GTK_CONTAINER(scrolled), view);
    g_object_set_data(G_OBJECT(scrolled), "md-view", view);

    /* DC focuses the returned widget; hand keyboard input to the text view. */
    gtk_widget_set_can_focus(scrolled, TRUE);
    g_signal_connect(scrolled, "focus-in-event",
                     G_CALLBACK(focus_text_view), view);
    g_signal_connect(scrolled, "map",
                     G_CALLBACK(map_focus_text_view), view);

    gtk_container_add(GTK_CONTAINER(parent), scrolled);
    gtk_widget_show_all(scrolled);

    if (zoom_points > 0) {
        apply_zoom(GTK_TEXT_VIEW(view), zoom_points);
    }
    g_signal_connect(view, "scroll-event", G_CALLBACK(zoom_on_scroll), view);

    md_render(GTK_TEXT_VIEW(view), text, length);
    g_free(text);

    return scrolled;
}

EXPORT void ListCloseWindow(void *list_win)
{
    if (list_win != NULL && GTK_IS_WIDGET(list_win)) {
        gtk_widget_destroy(GTK_WIDGET(list_win));
    }
}

EXPORT void ListGetDetectString(char *detect_string, int maxlen)
{
    if (detect_string != NULL && maxlen > 0) {
        g_strlcpy(detect_string, DETECT_STRING, (gsize)maxlen);
    }
}

static GtkTextView *view_from_window(void *list_win)
{
    if (list_win == NULL || !GTK_IS_WIDGET(list_win)) {
        return NULL;
    }
    return g_object_get_data(G_OBJECT(list_win), "md-view");
}

EXPORT int ListSendCommand(void *list_win, int command, int parameter)
{
    GtkTextView *view = view_from_window(list_win);
    GtkTextBuffer *buffer;

    (void)parameter;

    if (view == NULL) {
        return LISTPLUGIN_ERROR;
    }
    buffer = gtk_text_view_get_buffer(view);

    if (command == lc_copy) {
        GtkTextIter start;
        GtkTextIter end;

        if (gtk_text_buffer_get_selection_bounds(buffer, &start, &end)) {
            gchar *text = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
            GtkClipboard *clipboard =
                gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
            gtk_clipboard_set_text(clipboard, text, -1);
            g_free(text);
        }
        return LISTPLUGIN_OK;
    }

    if (command == lc_selectall) {
        GtkTextIter start;
        GtkTextIter end;

        gtk_text_buffer_get_start_iter(buffer, &start);
        gtk_text_buffer_get_end_iter(buffer, &end);
        gtk_text_buffer_select_range(buffer, &start, &end);
        return LISTPLUGIN_OK;
    }

    return LISTPLUGIN_ERROR;
}

static gboolean search_in_text(const gchar *text, const gchar *needle,
                               gboolean match_case, guint base,
                               guint *match_start, guint *match_length)
{
    const gchar *found;
    gchar *folded_text = NULL;
    gchar *folded_needle = NULL;

    if (needle[0] == '\0') {
        return FALSE;
    }

    if (match_case) {
        found = g_strstr_len(text, -1, needle);
        if (found == NULL) {
            return FALSE;
        }
        *match_start = base + (guint)g_utf8_pointer_to_offset(text, found);
        *match_length = (guint)g_utf8_strlen(needle, -1);
        return TRUE;
    }

    folded_text = g_utf8_casefold(text, -1);
    folded_needle = g_utf8_casefold(needle, -1);
    found = g_strstr_len(folded_text, -1, folded_needle);
    if (found != NULL) {
        *match_start = base + (guint)g_utf8_pointer_to_offset(folded_text, found);
        *match_length = (guint)g_utf8_strlen(folded_needle, -1);
    }
    g_free(folded_text);
    g_free(folded_needle);

    return found != NULL;
}

EXPORT int ListSearchText(void *list_win, char *search_string,
                          int search_parameter)
{
    GtkTextView *view = view_from_window(list_win);
    GtkTextBuffer *buffer;
    GtkTextIter start_iter;
    GtkTextIter end_iter;
    gchar *all_text;
    guint start_offset = 0;
    guint match_start;
    guint match_length;
    gboolean found;

    if (view == NULL || search_string == NULL || search_string[0] == '\0') {
        return LISTPLUGIN_ERROR;
    }

    buffer = gtk_text_view_get_buffer(view);
    gtk_text_buffer_get_start_iter(buffer, &start_iter);
    gtk_text_buffer_get_end_iter(buffer, &end_iter);
    all_text = gtk_text_buffer_get_text(buffer, &start_iter, &end_iter, FALSE);

    if (gtk_text_buffer_get_selection_bounds(buffer, &start_iter, &end_iter)) {
        start_offset = (guint)gtk_text_iter_get_offset(&end_iter);
    }

    found = search_in_text(g_utf8_offset_to_pointer(all_text, start_offset),
                           search_string,
                           (search_parameter & lcs_matchcase) != 0,
                           start_offset, &match_start, &match_length);
    if (!found && start_offset > 0) {
        found = search_in_text(all_text, search_string,
                               (search_parameter & lcs_matchcase) != 0,
                               0, &match_start, &match_length);
    }
    if (found) {
        GtkTextIter begin;
        GtkTextIter end;

        gtk_text_buffer_get_iter_at_offset(buffer, &begin, (gint)match_start);
        gtk_text_buffer_get_iter_at_offset(buffer, &end,
                                           (gint)(match_start + match_length));
        gtk_text_buffer_select_range(buffer, &begin, &end);
        gtk_text_view_scroll_to_iter(view, &begin, 0.0, TRUE, 0.5, 0.5);
    }

    g_free(all_text);
    return found ? LISTPLUGIN_OK : LISTPLUGIN_ERROR;
}

EXPORT const char *MarkdownGtkVersion(void)
{
    return "0.4.0";
}
