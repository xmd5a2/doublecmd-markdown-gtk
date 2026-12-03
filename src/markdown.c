/*
 * Markdown preview renderer for GTK2.
 *
 * md4c parses the document; the callbacks below insert text into a
 * GtkTextBuffer and attach tags instead of producing HTML. The renderer is
 * deliberately self-contained: links and images are shown as their labels
 * and alt text, raw HTML is inserted as plain text, and no remote resource
 * is ever loaded.
 */

#include "markdown.h"

#include "md4c.h"
#include "entity.h"

#include <string.h>

#define MAX_SPANS 32
#define MAX_LISTS 32
#define MAX_INDENT_TAGS 64
#define MARGIN_STEP 24

typedef struct {
    gchar *text;
    MD_ALIGN align;
} MdCell;

typedef struct {
    GPtrArray *cells;
} MdRow;

typedef struct {
    gboolean ordered;
    guint counter;
    int indent_step;
} MdList;

typedef struct {
    GtkTextBuffer *buffer;
    GtkTextView *view;

    GtkTextTag *em;
    GtkTextTag *strong;
    GtkTextTag *del;
    GtkTextTag *underline;
    GtkTextTag *code;
    GtkTextTag *code_block;
    GtkTextTag *link;
    GtkTextTag *image;
    GtkTextTag *hr;
    GtkTextTag *quote;
    GtkTextTag *admonition;
    GtkTextTag *table;
    GtkTextTag *table_head;
    GtkTextTag *heading[6];
    GdkColor muted;
    struct {
        int left;
        int indent;
        GtkTextTag *tag;
        GtkTextTag *marker;
    } indents[MAX_INDENT_TAGS];
    int indent_count;

    GtkTextTag *spans[MAX_SPANS];
    int span_depth;

    int heading_level;
    gboolean in_code;
    int quote_depth;
    int admonition_depth;
    int list_depth;
    int list_indent;
    MdList lists[MAX_LISTS];
    gboolean li_first_block;
    int item_hanging;
    int hanging_stack[MAX_LISTS];
    int hanging_depth;

    guint trailing_newlines;
    GString *pending;
    GtkTextTag *pending_extra;
    guint pending_chars;

    gboolean in_cell;
    GString *cell;
    MD_ALIGN cell_align;
    GPtrArray *rows;
    GPtrArray *row;
    guint table_head_rows;
} MdCtx;

static GtkTextTag *new_tag(GtkTextBuffer *buffer)
{
    return gtk_text_buffer_create_tag(buffer, NULL, NULL);
}

static GdkColor mix_colors(GdkColor a, GdkColor b, double ratio)
{
    GdkColor out;

    out.pixel = 0;
    out.red = (guint16)(a.red + (b.red - a.red) * ratio);
    out.green = (guint16)(a.green + (b.green - a.green) * ratio);
    out.blue = (guint16)(a.blue + (b.blue - a.blue) * ratio);
    return out;
}

static int find_indent_entry(MdCtx *ctx, int left, int indent)
{
    int i;

    for (i = 0; i < ctx->indent_count; i++) {
        if (ctx->indents[i].left == left && ctx->indents[i].indent == indent) {
            return i;
        }
    }
    if (ctx->indent_count >= MAX_INDENT_TAGS) {
        return -1;
    }

    i = ctx->indent_count++;
    ctx->indents[i].left = left;
    ctx->indents[i].indent = indent;
    ctx->indents[i].tag = new_tag(ctx->buffer);
    g_object_set(ctx->indents[i].tag,
                 "left-margin", left,
                 "indent", indent,
                 NULL);
    ctx->indents[i].marker = NULL;
    return i;
}

static GtkTextTag *make_indent_tag(MdCtx *ctx, int left, int indent)
{
    GtkTextTag *tag;
    int i;

    if (left == 0 && indent == 0) {
        return NULL;
    }
    i = find_indent_entry(ctx, left, indent);
    if (i >= 0) {
        return ctx->indents[i].tag;
    }

    tag = new_tag(ctx->buffer);
    g_object_set(tag, "left-margin", left, "indent", indent, NULL);
    return tag;
}

static void current_indent_values(MdCtx *ctx, int *left, int *indent)
{
    int content = ctx->list_indent +
                  (ctx->quote_depth + ctx->admonition_depth) * MARGIN_STEP;

    *left = content;
    *indent = 0;
    if (ctx->item_hanging > 0) {
        /* First line starts at the marker; wrapped lines and text after
         * the marker share the content indent. */
        *left = content - ctx->item_hanging;
        *indent = -ctx->item_hanging;
    }
}

static GtkTextTag *current_indent_tag(MdCtx *ctx)
{
    int left;
    int indent;

    current_indent_values(ctx, &left, &indent);
    return make_indent_tag(ctx, left, indent);
}

static GtkTextTag *current_marker_tag(MdCtx *ctx)
{
    GtkTextTag *tag;
    int left;
    int indent;
    int i;

    current_indent_values(ctx, &left, &indent);
    i = find_indent_entry(ctx, left, indent);
    if (i >= 0) {
        if (ctx->indents[i].marker == NULL) {
            ctx->indents[i].marker = new_tag(ctx->buffer);
            g_object_set(ctx->indents[i].marker,
                         "left-margin", left,
                         "indent", indent,
                         "foreground-gdk", &ctx->muted,
                         NULL);
        }
        return ctx->indents[i].marker;
    }

    tag = new_tag(ctx->buffer);
    g_object_set(tag,
                 "left-margin", left,
                 "indent", indent,
                 "foreground-gdk", &ctx->muted,
                 NULL);
    return tag;
}

static int measure_text_width(MdCtx *ctx, const char *text)
{
    PangoLayout *layout;
    int width = 0;
    int height = 0;

    layout = gtk_widget_create_pango_layout(GTK_WIDGET(ctx->view), text);
    pango_layout_get_pixel_size(layout, &width, &height);
    g_object_unref(layout);
    return width;
}

static void setup_tags(MdCtx *ctx)
{
    static const double heading_scale[6] = {1.70, 1.45, 1.28, 1.16, 1.06, 1.0};
    GtkStyle *style;
    GdkColor fg;
    GdkColor bg;
    GdkColor code_bg;
    GdkColor muted;
    GdkColor link;
    int i;

    gtk_widget_ensure_style(GTK_WIDGET(ctx->view));
    style = gtk_widget_get_style(GTK_WIDGET(ctx->view));
    fg = style->text[GTK_STATE_NORMAL];
    bg = style->base[GTK_STATE_NORMAL];
    code_bg = mix_colors(bg, fg, 0.10);
    muted = mix_colors(bg, fg, 0.55);

    link.pixel = 0;
    if ((int)fg.red + (int)fg.green + (int)fg.blue > 3 * 0x8000) {
        link.red = 0x9abc;
        link.green = 0xc0d8;
        link.blue = 0xffff;
    } else {
        link.red = 0x2a6d;
        link.green = 0x63b0;
        link.blue = 0xd0ff;
    }

    ctx->em = new_tag(ctx->buffer);
    g_object_set(ctx->em, "style", PANGO_STYLE_ITALIC, NULL);

    ctx->strong = new_tag(ctx->buffer);
    g_object_set(ctx->strong, "weight", PANGO_WEIGHT_BOLD, NULL);

    ctx->del = new_tag(ctx->buffer);
    g_object_set(ctx->del, "strikethrough", TRUE, NULL);

    ctx->underline = new_tag(ctx->buffer);
    g_object_set(ctx->underline, "underline", PANGO_UNDERLINE_SINGLE, NULL);

    ctx->code = new_tag(ctx->buffer);
    g_object_set(ctx->code,
                 "family", "Monospace",
                 "background-gdk", &code_bg,
                 NULL);

    ctx->code_block = new_tag(ctx->buffer);
    g_object_set(ctx->code_block,
                 "family", "Monospace",
                 "background-gdk", &code_bg,
                 "paragraph-background-gdk", &code_bg,
                 "left-margin", MARGIN_STEP,
                 "pixels-above-lines", 4,
                 "pixels-below-lines", 4,
                 NULL);

    ctx->link = new_tag(ctx->buffer);
    g_object_set(ctx->link,
                 "foreground-gdk", &link,
                 "underline", PANGO_UNDERLINE_SINGLE,
                 NULL);

    ctx->image = new_tag(ctx->buffer);
    g_object_set(ctx->image,
                 "style", PANGO_STYLE_ITALIC,
                 "foreground-gdk", &muted,
                 NULL);

    ctx->hr = new_tag(ctx->buffer);
    g_object_set(ctx->hr, "foreground-gdk", &muted, NULL);

    ctx->quote = new_tag(ctx->buffer);
    g_object_set(ctx->quote, "foreground-gdk", &muted, NULL);

    ctx->admonition = new_tag(ctx->buffer);
    g_object_set(ctx->admonition, "foreground-gdk", &muted, NULL);

    ctx->table = new_tag(ctx->buffer);
    g_object_set(ctx->table, "family", "Monospace", NULL);

    ctx->table_head = new_tag(ctx->buffer);
    g_object_set(ctx->table_head, "weight", PANGO_WEIGHT_BOLD, NULL);

    ctx->muted = muted;

    for (i = 0; i < 6; i++) {
        ctx->heading[i] = new_tag(ctx->buffer);
        g_object_set(ctx->heading[i],
                     "weight", PANGO_WEIGHT_BOLD,
                     "scale", heading_scale[i],
                     "pixels-above-lines", 8,
                     "pixels-below-lines", 3,
                     NULL);
    }
}

static void apply_tag_range(GtkTextBuffer *buffer, GtkTextTag *tag,
                            guint start, guint stop)
{
    GtkTextIter begin;
    GtkTextIter end;

    if (tag == NULL || start >= stop) {
        return;
    }
    gtk_text_buffer_get_iter_at_offset(buffer, &begin, (gint)start);
    gtk_text_buffer_get_iter_at_offset(buffer, &end, (gint)stop);
    gtk_text_buffer_apply_tag(buffer, tag, &begin, &end);
}

/* Applies all active formatting to the text collected since the last flush. */
static void flush_pending(MdCtx *ctx)
{
    GtkTextBuffer *buffer = ctx->buffer;
    guint start;
    guint stop;
    GtkTextIter end;
    int i;

    if (ctx->pending == NULL || ctx->pending->len == 0) {
        return;
    }

    start = gtk_text_buffer_get_char_count(buffer);
    gtk_text_buffer_get_end_iter(buffer, &end);
    gtk_text_buffer_insert(buffer, &end, ctx->pending->str,
                           (gint)ctx->pending->len);
    stop = gtk_text_buffer_get_char_count(buffer);

    for (i = 0; i < ctx->span_depth; i++) {
        apply_tag_range(buffer, ctx->spans[i], start, stop);
    }
    if (ctx->heading_level > 0) {
        apply_tag_range(buffer, ctx->heading[ctx->heading_level - 1],
                        start, stop);
    }
    if (ctx->in_code) {
        apply_tag_range(buffer, ctx->code_block, start, stop);
    }
    if (ctx->quote_depth > 0) {
        apply_tag_range(buffer, ctx->quote, start, stop);
    }
    if (ctx->admonition_depth > 0) {
        apply_tag_range(buffer, ctx->admonition, start, stop);
    }
    apply_tag_range(buffer, current_indent_tag(ctx), start, stop);
    apply_tag_range(buffer, ctx->pending_extra, start, stop);

    g_string_truncate(ctx->pending, 0);
    ctx->pending_extra = NULL;
    ctx->pending_chars = 0;
}

/* Queues text with all active formatting plus one optional extra tag. */
static void insert_text(MdCtx *ctx, const char *text, gssize len,
                        GtkTextTag *extra)
{
    guint tail = 0;
    gssize i;

    if (text == NULL || len == 0) {
        return;
    }
    if (len < 0) {
        len = (gssize)strlen(text);
    }

    if (ctx->in_cell) {
        g_string_append_len(ctx->cell, text, len);
        return;
    }

    if (extra != ctx->pending_extra) {
        flush_pending(ctx);
    }
    g_string_append_len(ctx->pending, text, len);
    ctx->pending_extra = extra;
    ctx->pending_chars += (guint)g_utf8_strlen(text, len);

    for (i = len - 1; i >= 0 && text[i] == '\n'; i--) {
        tail++;
    }
    ctx->trailing_newlines = tail;
}

static void insert_plain(MdCtx *ctx, const char *text, gssize len)
{
    insert_text(ctx, text, len, NULL);
}

static void ensure_newlines(MdCtx *ctx, guint count)
{
    char buf[8];
    guint add;

    if (gtk_text_buffer_get_char_count(ctx->buffer) + ctx->pending_chars == 0) {
        return;
    }
    if (ctx->trailing_newlines >= count) {
        return;
    }
    add = count - ctx->trailing_newlines;
    if (add > sizeof(buf)) {
        add = sizeof(buf);
    }
    memset(buf, '\n', add);
    insert_plain(ctx, buf, (gssize)add);
}

static void block_start(MdCtx *ctx)
{
    if (ctx->li_first_block) {
        ctx->li_first_block = FALSE;
        return;
    }
    ensure_newlines(ctx, 2);
}

static void push_span(MdCtx *ctx, GtkTextTag *tag)
{
    flush_pending(ctx);
    if (ctx->span_depth < MAX_SPANS) {
        ctx->spans[ctx->span_depth++] = tag;
    }
}

static void pop_span(MdCtx *ctx)
{
    flush_pending(ctx);
    if (ctx->span_depth > 0) {
        ctx->span_depth--;
    }
}

static gchar *attribute_dup(const MD_ATTRIBUTE *attr)
{
    if (attr == NULL || attr->text == NULL) {
        return g_strdup("");
    }
    return g_strndup(attr->text, attr->size);
}

static void free_cell(gpointer data)
{
    MdCell *cell = data;

    if (cell != NULL) {
        g_free(cell->text);
        g_free(cell);
    }
}

static void free_row(gpointer data)
{
    MdRow *row = data;

    if (row != NULL) {
        if (row->cells != NULL) {
            g_ptr_array_free(row->cells, TRUE);
        }
        g_free(row);
    }
}

static gchar *sanitize_cell_text(gchar *text)
{
    gchar *p;

    for (p = text; *p != '\0'; p++) {
        if (*p == '\n' || *p == '\r' || *p == '\t') {
            *p = ' ';
        }
    }
    return text;
}

static void append_aligned(GString *line, const char *text, gint width,
                           MD_ALIGN align)
{
    gint text_width = (gint)g_utf8_strlen(text, -1);
    gint pad = width - text_width;

    if (pad < 0) {
        pad = 0;
    }
    if (align == MD_ALIGN_RIGHT) {
        g_string_append_printf(line, "%*s", pad, "");
        g_string_append(line, text);
    } else if (align == MD_ALIGN_CENTER) {
        gint left = pad / 2;
        g_string_append_printf(line, "%*s", left, "");
        g_string_append(line, text);
        g_string_append_printf(line, "%*s", pad - left, "");
    } else {
        g_string_append(line, text);
        g_string_append_printf(line, "%*s", pad, "");
    }
}

static void render_table(MdCtx *ctx)
{
    guint nrows = ctx->rows != NULL ? ctx->rows->len : 0;
    guint ncols = 0;
    gint *widths;
    guint r;
    guint c;

    if (nrows == 0) {
        return;
    }
    for (r = 0; r < nrows; r++) {
        MdRow *row = g_ptr_array_index(ctx->rows, r);
        if (row->cells->len > ncols) {
            ncols = (guint)row->cells->len;
        }
    }
    if (ncols == 0) {
        return;
    }

    widths = g_new0(gint, ncols);
    for (r = 0; r < nrows; r++) {
        MdRow *row = g_ptr_array_index(ctx->rows, r);
        for (c = 0; c < row->cells->len && c < ncols; c++) {
            MdCell *cell = g_ptr_array_index(row->cells, c);
            gint width = (gint)g_utf8_strlen(cell->text, -1);
            if (width > widths[c]) {
                widths[c] = width;
            }
        }
    }

    for (r = 0; r < nrows; r++) {
        MdRow *row = g_ptr_array_index(ctx->rows, r);
        GString *line = g_string_new(NULL);
        guint start;
        guint stop;

        for (c = 0; c < ncols; c++) {
            if (c > 0) {
                g_string_append(line, "  ");
            }
            if (c < row->cells->len) {
                MdCell *cell = g_ptr_array_index(row->cells, c);
                append_aligned(line, cell->text, widths[c], cell->align);
            } else {
                append_aligned(line, "", widths[c], MD_ALIGN_DEFAULT);
            }
        }

        flush_pending(ctx);
        start = gtk_text_buffer_get_char_count(ctx->buffer);
        insert_text(ctx, line->str, (gssize)line->len, ctx->table);
        flush_pending(ctx);
        stop = gtk_text_buffer_get_char_count(ctx->buffer);
        if (r < ctx->table_head_rows) {
            apply_tag_range(ctx->buffer, ctx->table_head, start, stop);
        }
        g_string_free(line, TRUE);
        insert_plain(ctx, "\n", 1);

        if (r + 1 == ctx->table_head_rows) {
            GString *separator = g_string_new(NULL);
            guint rule_start;
            guint rule_stop;

            for (c = 0; c < ncols; c++) {
                gint k;
                if (c > 0) {
                    g_string_append(separator, "  ");
                }
                for (k = 0; k < widths[c]; k++) {
                    g_string_append(separator, "\342\224\200");
                }
            }
            flush_pending(ctx);
            rule_start = gtk_text_buffer_get_char_count(ctx->buffer);
            insert_text(ctx, separator->str, (gssize)separator->len,
                        ctx->table);
            flush_pending(ctx);
            rule_stop = gtk_text_buffer_get_char_count(ctx->buffer);
            apply_tag_range(ctx->buffer, ctx->hr, rule_start, rule_stop);
            g_string_free(separator, TRUE);
            insert_plain(ctx, "\n", 1);
        }
    }

    g_free(widths);
}

static void table_begin(MdCtx *ctx, const MD_BLOCK_TABLE_DETAIL *detail)
{
    flush_pending(ctx);
    ctx->in_cell = FALSE;
    ctx->cell = NULL;
    ctx->row = NULL;
    ctx->rows = g_ptr_array_new_with_free_func(free_row);
    ctx->table_head_rows = detail->head_row_count > 0
                               ? detail->head_row_count
                               : 1;
}

static void table_end(MdCtx *ctx)
{
    flush_pending(ctx);
    render_table(ctx);
    if (ctx->rows != NULL) {
        g_ptr_array_free(ctx->rows, TRUE);
        ctx->rows = NULL;
    }
    ctx->row = NULL;
    ensure_newlines(ctx, 2);
}

static void table_row_begin(MdCtx *ctx)
{
    if (ctx->row != NULL) {
        g_ptr_array_free(ctx->row, TRUE);
    }
    ctx->row = g_ptr_array_new_with_free_func(free_cell);
}

static void table_row_end(MdCtx *ctx)
{
    if (ctx->row == NULL) {
        return;
    }
    if (ctx->row->len > 0 && ctx->rows != NULL) {
        MdRow *row = g_new0(MdRow, 1);
        row->cells = ctx->row;
        g_ptr_array_add(ctx->rows, row);
    } else {
        g_ptr_array_free(ctx->row, TRUE);
    }
    ctx->row = NULL;
}

static void table_cell_begin(MdCtx *ctx, const MD_BLOCK_TD_DETAIL *detail)
{
    flush_pending(ctx);
    if (ctx->row == NULL) {
        table_row_begin(ctx);
    }
    if (ctx->cell != NULL) {
        g_string_free(ctx->cell, TRUE);
    }
    ctx->cell = g_string_new(NULL);
    ctx->cell_align = detail != NULL ? detail->align : MD_ALIGN_DEFAULT;
    ctx->in_cell = TRUE;
}

static void table_cell_end(MdCtx *ctx)
{
    MdCell *cell;

    if (!ctx->in_cell || ctx->cell == NULL || ctx->row == NULL) {
        return;
    }
    cell = g_new0(MdCell, 1);
    cell->text = sanitize_cell_text(g_string_free(ctx->cell, FALSE));
    cell->align = ctx->cell_align;
    g_ptr_array_add(ctx->row, cell);
    ctx->cell = NULL;
    ctx->in_cell = FALSE;
}

static int on_enter_block(MD_BLOCKTYPE type, void *detail, void *userdata)
{
    MdCtx *ctx = userdata;

    switch (type) {
    case MD_BLOCK_DOC:
        break;

    case MD_BLOCK_QUOTE:
        block_start(ctx);
        flush_pending(ctx);
        ctx->quote_depth++;
        break;

    case MD_BLOCK_UL:
        ensure_newlines(ctx, 1);
        ctx->li_first_block = FALSE;
        flush_pending(ctx);
        if (ctx->list_depth < MAX_LISTS) {
            int step = ctx->list_depth == 0 ? 32 : 16;
            ctx->lists[ctx->list_depth].ordered = FALSE;
            ctx->lists[ctx->list_depth].counter = 0;
            ctx->lists[ctx->list_depth].indent_step = step;
            ctx->list_indent += step;
            ctx->list_depth++;
        }
        break;

    case MD_BLOCK_OL: {
        const MD_BLOCK_OL_DETAIL *ol = detail;
        ensure_newlines(ctx, 1);
        ctx->li_first_block = FALSE;
        flush_pending(ctx);
        if (ctx->list_depth < MAX_LISTS) {
            int step = ctx->list_depth == 0 ? 32 : 28;
            ctx->lists[ctx->list_depth].ordered = TRUE;
            ctx->lists[ctx->list_depth].counter = ol->start;
            ctx->lists[ctx->list_depth].indent_step = step;
            ctx->list_indent += step;
            ctx->list_depth++;
        }
        break;
    }

    case MD_BLOCK_LI: {
        const MD_BLOCK_LI_DETAIL *li = detail;
        gchar marker[32];

        ensure_newlines(ctx, 1);
        if (li != NULL && li->is_task) {
            g_snprintf(marker, sizeof(marker), "%s ",
                       (li->task_mark == 'x' || li->task_mark == 'X')
                           ? "[x]"
                           : "[ ]");
        } else if (ctx->list_depth > 0 &&
                   ctx->lists[ctx->list_depth - 1].ordered) {
            MdList *list = &ctx->lists[ctx->list_depth - 1];
            g_snprintf(marker, sizeof(marker), "%u. ", list->counter++);
        } else {
            g_snprintf(marker, sizeof(marker), "\342\200\242 ");
        }
        flush_pending(ctx);
        if (ctx->hanging_depth < MAX_LISTS) {
            ctx->hanging_stack[ctx->hanging_depth++] = ctx->item_hanging;
        }
        ctx->item_hanging = measure_text_width(ctx, marker);
        insert_text(ctx, marker, -1, current_marker_tag(ctx));
        ctx->li_first_block = TRUE;
        break;
    }

    case MD_BLOCK_HR:
        block_start(ctx);
        insert_text(ctx,
                    "\342\224\200\342\224\200\342\224\200\342\224\200"
                    "\342\224\200\342\224\200\342\224\200\342\224\200"
                    "\342\224\200\342\224\200\342\224\200\342\224\200"
                    "\342\224\200\342\224\200\342\224\200\342\224\200"
                    "\342\224\200\342\224\200\342\224\200\342\224\200",
                    -1, ctx->hr);
        ensure_newlines(ctx, 2);
        break;

    case MD_BLOCK_H: {
        const MD_BLOCK_H_DETAIL *h = detail;
        block_start(ctx);
        flush_pending(ctx);
        ctx->heading_level = h->level >= 1 && h->level <= 6 ? (int)h->level : 6;
        break;
    }

    case MD_BLOCK_CODE:
        block_start(ctx);
        flush_pending(ctx);
        ctx->in_code = TRUE;
        break;

    case MD_BLOCK_HTML:
        block_start(ctx);
        flush_pending(ctx);
        ctx->in_code = TRUE;
        break;

    case MD_BLOCK_P:
        block_start(ctx);
        break;

    case MD_BLOCK_TABLE:
        block_start(ctx);
        table_begin(ctx, detail);
        break;

    case MD_BLOCK_THEAD:
    case MD_BLOCK_TBODY:
        break;

    case MD_BLOCK_TR:
        table_row_begin(ctx);
        break;

    case MD_BLOCK_TH:
    case MD_BLOCK_TD:
        table_cell_begin(ctx, detail);
        break;

    case MD_BLOCK_FOOTNOTE_DEF_SECTION:
        block_start(ctx);
        insert_text(ctx, "Footnotes", -1, ctx->heading[5]);
        ensure_newlines(ctx, 2);
        break;

    case MD_BLOCK_FOOTNOTE_DEF: {
        const MD_BLOCK_FOOTNOTE_DEF_DETAIL *def = detail;
        gchar *label = attribute_dup(&def->label);
        gchar *marker = g_strdup_printf("[%s] ", label);

        ensure_newlines(ctx, 1);
        insert_text(ctx, marker, -1, ctx->strong);
        ctx->li_first_block = TRUE;
        g_free(marker);
        g_free(label);
        break;
    }

    case MD_BLOCK_ADMONITION: {
        const MD_BLOCK_ADMONITION_DETAIL *admonition = detail;
        gchar *type = attribute_dup(&admonition->type);
        gchar *label;

        block_start(ctx);
        if (type[0] != '\0') {
            type[0] = (gchar)g_ascii_toupper(type[0]);
        }
        label = g_strdup_printf("%s: ", type[0] != '\0' ? type : "Note");
        flush_pending(ctx);
        ctx->admonition_depth++;
        insert_text(ctx, label, -1, ctx->strong);
        ctx->li_first_block = TRUE;
        g_free(label);
        g_free(type);
        break;
    }

    case MD_BLOCK_BLANK:
        break;

    default:
        break;
    }
    return 0;
}

static int on_leave_block(MD_BLOCKTYPE type, void *detail, void *userdata)
{
    MdCtx *ctx = userdata;

    (void)detail;

    switch (type) {
    case MD_BLOCK_P:
        flush_pending(ctx);
        if (ctx->list_depth > 0) {
            /* Only the first paragraph shares the line with the marker. */
            ctx->item_hanging = 0;
        }
        break;

    case MD_BLOCK_QUOTE:
        flush_pending(ctx);
        if (ctx->quote_depth > 0) {
            ctx->quote_depth--;
        }
        ensure_newlines(ctx, ctx->list_depth > 0 ? 1 : 2);
        break;

    case MD_BLOCK_UL:
    case MD_BLOCK_OL:
        flush_pending(ctx);
        if (ctx->list_depth > 0) {
            ctx->list_depth--;
            ctx->list_indent -= ctx->lists[ctx->list_depth].indent_step;
        }
        ensure_newlines(ctx, ctx->list_depth > 0 ? 1 : 2);
        break;

    case MD_BLOCK_LI:
        flush_pending(ctx);
        if (ctx->hanging_depth > 0) {
            ctx->item_hanging = ctx->hanging_stack[--ctx->hanging_depth];
        } else {
            ctx->item_hanging = 0;
        }
        break;

    case MD_BLOCK_H:
        flush_pending(ctx);
        ctx->heading_level = 0;
        break;

    case MD_BLOCK_CODE:
    case MD_BLOCK_HTML:
        flush_pending(ctx);
        ctx->in_code = FALSE;
        ensure_newlines(ctx, 2);
        break;

    case MD_BLOCK_TABLE:
        table_end(ctx);
        break;

    case MD_BLOCK_TR:
        table_row_end(ctx);
        break;

    case MD_BLOCK_TH:
    case MD_BLOCK_TD:
        table_cell_end(ctx);
        break;

    case MD_BLOCK_ADMONITION:
        flush_pending(ctx);
        if (ctx->admonition_depth > 0) {
            ctx->admonition_depth--;
        }
        ensure_newlines(ctx, 2);
        break;

    default:
        break;
    }
    return 0;
}

static int on_enter_span(MD_SPANTYPE type, void *detail, void *userdata)
{
    MdCtx *ctx = userdata;

    switch (type) {
    case MD_SPAN_EM:
        push_span(ctx, ctx->em);
        break;
    case MD_SPAN_STRONG:
        push_span(ctx, ctx->strong);
        break;
    case MD_SPAN_A:
        push_span(ctx, ctx->link);
        break;
    case MD_SPAN_IMG:
        push_span(ctx, ctx->image);
        insert_plain(ctx, "[", 1);
        break;
    case MD_SPAN_CODE:
        push_span(ctx, ctx->code);
        break;
    case MD_SPAN_DEL:
        push_span(ctx, ctx->del);
        break;
    case MD_SPAN_INS:
    case MD_SPAN_U:
        push_span(ctx, ctx->underline);
        break;
    case MD_SPAN_FOOTNOTE_REF: {
        const MD_SPAN_FOOTNOTE_REF_DETAIL *ref = detail;
        gchar *label = attribute_dup(&ref->label);
        gchar *marker;

        if (label[0] == '\0') {
            g_free(label);
            label = g_strdup_printf("%u", ref->id);
        }
        marker = g_strdup_printf("[%s]", label);
        insert_text(ctx, marker, -1, ctx->link);
        g_free(marker);
        g_free(label);
        break;
    }
    case MD_SPAN_LATEXMATH:
    case MD_SPAN_LATEXMATH_DISPLAY:
        push_span(ctx, ctx->code);
        insert_plain(ctx, "$", 1);
        break;
    default:
        break;
    }
    return 0;
}

static int on_leave_span(MD_SPANTYPE type, void *detail, void *userdata)
{
    MdCtx *ctx = userdata;

    (void)detail;

    switch (type) {
    case MD_SPAN_EM:
    case MD_SPAN_STRONG:
    case MD_SPAN_A:
    case MD_SPAN_CODE:
    case MD_SPAN_DEL:
    case MD_SPAN_INS:
    case MD_SPAN_U:
    case MD_SPAN_LATEXMATH:
    case MD_SPAN_LATEXMATH_DISPLAY:
        pop_span(ctx);
        break;
    case MD_SPAN_IMG:
        insert_plain(ctx, "]", 1);
        pop_span(ctx);
        break;
    default:
        break;
    }
    return 0;
}

static int hex_value(MD_CHAR c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static void insert_codepoint(MdCtx *ctx, unsigned codepoint)
{
    gchar utf8[8];
    gint length;

    if (codepoint == 0 || codepoint > 0x10ffff ||
        (codepoint >= 0xd800 && codepoint <= 0xdfff)) {
        insert_plain(ctx, "\357\277\275", 3);
        return;
    }
    length = g_unichar_to_utf8((gunichar)codepoint, utf8);
    insert_plain(ctx, utf8, length);
}

static void insert_entity(MdCtx *ctx, const MD_CHAR *text, MD_SIZE size)
{
    if (size > 3 && text[1] == '#') {
        unsigned codepoint = 0;
        MD_SIZE i;

        if (text[2] == 'x' || text[2] == 'X') {
            for (i = 3; i < size - 1; i++) {
                int value = hex_value(text[i]);
                if (value < 0) {
                    insert_plain(ctx, text, (gssize)size);
                    return;
                }
                codepoint = codepoint * 16 + (unsigned)value;
            }
        } else {
            for (i = 2; i < size - 1; i++) {
                if (text[i] < '0' || text[i] > '9') {
                    insert_plain(ctx, text, (gssize)size);
                    return;
                }
                codepoint = codepoint * 10 + (unsigned)(text[i] - '0');
            }
        }
        insert_codepoint(ctx, codepoint);
        return;
    }

    {
        const ENTITY *entity = entity_lookup(text, size);
        if (entity != NULL) {
            insert_codepoint(ctx, entity->codepoints[0]);
            if (entity->codepoints[1] != 0) {
                insert_codepoint(ctx, entity->codepoints[1]);
            }
            return;
        }
    }

    insert_plain(ctx, text, (gssize)size);
}

static int on_text(MD_TEXTTYPE type, const MD_CHAR *text, MD_SIZE size,
                   void *userdata)
{
    MdCtx *ctx = userdata;

    switch (type) {
    case MD_TEXT_NULLCHAR:
        insert_plain(ctx, "\357\277\275", 3);
        break;

    case MD_TEXT_BR:
    case MD_TEXT_SOFTBR:
        insert_plain(ctx, " ", 1);
        break;

    case MD_TEXT_ENTITY: {
        insert_entity(ctx, text, size);
        break;
    }

    default:
        insert_plain(ctx, text, (gssize)size);
        break;
    }
    return 0;
}

static void trim_trailing_newlines(MdCtx *ctx)
{
    GtkTextBuffer *buffer = ctx->buffer;
    flush_pending(ctx);
    guint total = gtk_text_buffer_get_char_count(buffer);
    GtkTextIter begin;
    GtkTextIter end;

    if (total == 0) {
        return;
    }
    if (ctx->trailing_newlines == 0) {
        insert_plain(ctx, "\n", 1);
        return;
    }
    if (ctx->trailing_newlines == 1) {
        return;
    }

    gtk_text_buffer_get_iter_at_offset(buffer, &begin,
                                       (gint)(total - (ctx->trailing_newlines - 1)));
    gtk_text_buffer_get_end_iter(buffer, &end);
    gtk_text_buffer_delete(buffer, &begin, &end);
    ctx->trailing_newlines = 1;
}

void md_render(GtkTextView *view, const char *text, gsize len)
{
    MdCtx ctx;
    MD_PARSER parser;

    memset(&ctx, 0, sizeof(ctx));
    ctx.buffer = gtk_text_view_get_buffer(view);
    ctx.view = view;
    ctx.pending = g_string_new(NULL);

    gtk_text_buffer_set_text(ctx.buffer, "", 0);
    setup_tags(&ctx);

    memset(&parser, 0, sizeof(parser));
    parser.flags = MD_DIALECT_GITHUB;
    parser.enter_block = on_enter_block;
    parser.leave_block = on_leave_block;
    parser.enter_span = on_enter_span;
    parser.leave_span = on_leave_span;
    parser.text = on_text;

    md_parse(text, (MD_SIZE)len, &parser, &ctx);
    flush_pending(&ctx);
    trim_trailing_newlines(&ctx);

    {
        GtkTextIter start;
        gtk_text_buffer_get_start_iter(ctx.buffer, &start);
        gtk_text_view_scroll_to_iter(view, &start, 0.0, FALSE, 0.0, 0.0);
    }

    g_string_free(ctx.pending, TRUE);
}
