/*
 * Semantic real-image walker: enumerates source images (Image XObjects and inline
 * images) in paint order, including images painted inside Form XObjects, with
 * their object identity, placement and opacity state. No image payload is
 * decoded and no text/glyph records are produced. See pdf_semantic_internal.h.
 */

#include "pdf_semantic_internal.h"

#include <math.h>
#include <string.h>

#include "pdf_text_private.h"

#define SEMANTIC_MAX_FORM_DEPTH 32u
#define SEMANTIC_MAX_OPERANDS 64u

typedef struct SemanticScope {
    QwPdfObj *resources;
    uint32_t kind;
    uint32_t depth;
    int64_t object_number;
    int64_t generation;
    const char *name;
} SemanticScope;

typedef struct SemanticState {
    QwPdfLayoutMatrix ctm;
    double fill_alpha;
    double stroke_alpha;
    char blend_mode[32];
    int gs_has_smask;
    int64_t gs_smask_object;
    int64_t gs_smask_generation;
} SemanticState;

typedef struct SemanticCtx {
    QwPdfDocument *document;
    QwArena *arena;
    QwPdfSemanticImage *items;
    size_t count;
    size_t capacity;
    SemanticState state;
    SemanticState stack[32];
    size_t stack_depth;
    SemanticScope scopes[SEMANTIC_MAX_FORM_DEPTH + 1u];
    uint32_t scope_depth;
    uint32_t paint_index;
    uint32_t inline_total;
    int failed;
    QwStatus status;
    QwError error;
} SemanticCtx;

typedef struct SemanticInline {
    uint32_t width;
    uint32_t height;
    uint32_t bits;
    uint32_t components;
    int is_image_mask;
    size_t offset;
    int has_error;
} SemanticInline;

/* -------------------------------------------------------------- helpers --- */

static QwPdfLayoutMatrix t08_identity(void) {
    QwPdfLayoutMatrix m;
    m.a = 1.0;
    m.b = 0.0;
    m.c = 0.0;
    m.d = 1.0;
    m.e = 0.0;
    m.f = 0.0;
    return m;
}

/* first x second, matching the layout producer's concat order (m x ctm). */
static QwPdfLayoutMatrix t08_concat(const QwPdfLayoutMatrix *first,
                                    const QwPdfLayoutMatrix *second) {
    QwPdfLayoutMatrix r;
    r.a = first->a * second->a + first->b * second->c;
    r.b = first->a * second->b + first->b * second->d;
    r.c = first->c * second->a + first->d * second->c;
    r.d = first->c * second->b + first->d * second->d;
    r.e = first->e * second->a + first->f * second->c + second->e;
    r.f = first->e * second->b + first->f * second->d + second->f;
    return r;
}

static QwPdfLayoutPoint t08_apply(const QwPdfLayoutMatrix *m, double x,
                                  double y) {
    QwPdfLayoutPoint p;
    p.x = m->a * x + m->c * y + m->e;
    p.y = m->b * x + m->d * y + m->f;
    return p;
}

static void t08_fail(SemanticCtx *ctx, QwStatus status, const char *code,
                     const char *message) {
    if (ctx->failed) {
        return;
    }
    ctx->failed = 1;
    ctx->status = status;
    qw_error_set(&ctx->error, status, code, message);
}

static void *t08_alloc(SemanticCtx *ctx, size_t size) {
    void *p;
    if (ctx->failed) {
        return NULL;
    }
    p = qw_arena_alloc(ctx->arena, size > 0u ? size : 1u, sizeof(void *));
    if (p == NULL) {
        t08_fail(ctx, QW_STATUS_ERR_OUT_OF_MEMORY,
                 QW_PDF_SEMANTIC_ERROR_OUT_OF_MEMORY,
                 "cannot allocate semantic image scratch memory");
    }
    return p;
}

static const char *t08_strdup(SemanticCtx *ctx, const char *text) {
    size_t length;
    char *copy;
    if (text == NULL) {
        return NULL;
    }
    length = strlen(text);
    copy = (char *)t08_alloc(ctx, length + 1u);
    if (copy != NULL) {
        memcpy(copy, text, length + 1u);
    }
    return copy;
}

static int t08_name_is(QwPdfDocument *document, QwPdfObj *object,
                       const char *expected) {
    const char *name = qw_pdf_obj_name(document, object);
    return name != NULL && strcmp(name, expected) == 0;
}

static QwPdfObj *t08_obj_get(QwPdfDocument *document, QwPdfObj *object,
                             const char *key) {
    if (object == NULL) {
        return NULL;
    }
    if (object->kind == QW_PDF_STREAM) {
        return qw_pdf_stream_dict_get(document, object, key);
    }
    if (object->kind == QW_PDF_DICT) {
        return qw_pdf_dict_get(document, object, key);
    }
    return NULL;
}

static double t08_clamp_alpha(double value) {
    if (!(value >= 0.0)) {
        return 0.0;
    }
    if (value > 1.0) {
        return 1.0;
    }
    return value;
}

/* --------------------------------------------------- optional content --- */

/* Best-effort default-configuration (/OCProperties /D /OFF) visibility.
 * A complete layer model is handled by the hidden-text/scan layer; this keeps
 * a visible flag meaningful for images whose /OC entry is listed in the
 * default OFF array. */
static int t08_ocg_off(QwPdfDocument *document, int64_t number) {
    QwPdfObj *root;
    QwPdfObj *properties;
    QwPdfObj *config;
    QwPdfObj *off;
    size_t count;
    size_t index;

    if (number == 0) {
        return 0;
    }
    root = qw_pdf_resolve(document, document->root);
    properties = qw_pdf_resolve(
        document, qw_pdf_dict_get(document, root, "OCProperties"));
    config = qw_pdf_resolve(
        document, qw_pdf_dict_get(document, properties, "D"));
    off = qw_pdf_resolve(document, qw_pdf_dict_get(document, config, "OFF"));
    if (off == NULL || off->kind != QW_PDF_ARRAY) {
        return 0;
    }
    count = off->value.array.count;
    for (index = 0u; index < count; ++index) {
        QwPdfObj *entry = qw_pdf_resolve(
            document, qw_pdf_array_get(document, off, index));
        if (entry != NULL && entry->object_number == number) {
            return 1;
        }
    }
    return 0;
}

static int t08_oc_visible(QwPdfDocument *document, QwPdfObj *oc_entry,
                          int *out_has_oc) {
    QwPdfObj *oc;
    QwPdfObj *members;
    size_t count;
    size_t index;

    *out_has_oc = 0;
    if (oc_entry == NULL) {
        return 1;
    }
    oc = qw_pdf_resolve(document, oc_entry);
    if (oc == NULL) {
        return 1;
    }
    *out_has_oc = 1;
    members = qw_pdf_dict_get(document, oc, "OCGs");
    if (members != NULL && members->kind == QW_PDF_ARRAY) {
        count = members->value.array.count;
        for (index = 0u; index < count; ++index) {
            QwPdfObj *member = qw_pdf_resolve(
                document, qw_pdf_array_get(document, members, index));
            if (member != NULL && !t08_ocg_off(document, member->object_number)) {
                return 1;
            }
        }
        return 0;
    }
    return !t08_ocg_off(document, oc->object_number);
}

/* ----------------------------------------------------------- geometry --- */

static void t08_set_geometry(SemanticCtx *ctx, QwPdfSemanticImage *item) {
    static const double unit[4][2] = {{0.0, 0.0},
                                      {1.0, 0.0},
                                      {1.0, 1.0},
                                      {0.0, 1.0}};
    size_t index;
    QwPdfLayoutPoint p;
    QwPdfLayoutPoint first;

    item->ctm = ctx->state.ctm;
    first = t08_apply(&item->ctm, unit[0][0], unit[0][1]);
    item->quad.corner[0] = first;
    item->bbox.x0 = item->bbox.x1 = first.x;
    item->bbox.y0 = item->bbox.y1 = first.y;
    for (index = 1u; index < 4u; ++index) {
        p = t08_apply(&item->ctm, unit[index][0], unit[index][1]);
        item->quad.corner[index] = p;
        if (p.x < item->bbox.x0) item->bbox.x0 = p.x;
        if (p.x > item->bbox.x1) item->bbox.x1 = p.x;
        if (p.y < item->bbox.y0) item->bbox.y0 = p.y;
        if (p.y > item->bbox.y1) item->bbox.y1 = p.y;
    }
    if (item->ctm.a < 0.0) {
        item->flags |= QW_PDF_SEMANTIC_IMAGE_FLAG_FLIP_X;
    }
    if (item->ctm.d < 0.0) {
        item->flags |= QW_PDF_SEMANTIC_IMAGE_FLAG_FLIP_Y;
    }
}

static QwPdfSemanticImage *t08_add_item(SemanticCtx *ctx) {
    QwPdfSemanticImage *item;

    if (ctx->failed) {
        return NULL;
    }
    if (ctx->count == ctx->capacity) {
        size_t capacity = ctx->capacity ? ctx->capacity * 2u : 8u;
        QwPdfSemanticImage *grown = (QwPdfSemanticImage *)qw_arena_alloc(
            ctx->arena, capacity * sizeof(*grown), sizeof(void *));
        if (grown == NULL) {
            t08_fail(ctx, QW_STATUS_ERR_OUT_OF_MEMORY,
                     QW_PDF_SEMANTIC_ERROR_OUT_OF_MEMORY,
                     "cannot grow the semantic image list");
            return NULL;
        }
        if (ctx->items != NULL) {
            memcpy(grown, ctx->items, ctx->count * sizeof(*grown));
        }
        ctx->items = grown;
        ctx->capacity = capacity;
    }
    item = &ctx->items[ctx->count];
    memset(item, 0, sizeof(*item));
    item->paint_index = ctx->paint_index++;
    item->scope_kind = ctx->scopes[ctx->scope_depth].kind;
    item->scope_depth = ctx->scopes[ctx->scope_depth].depth;
    item->scope_object_number = ctx->scopes[ctx->scope_depth].object_number;
    item->scope_generation = ctx->scopes[ctx->scope_depth].generation;
    item->scope_name = ctx->scopes[ctx->scope_depth].name;
    if (item->scope_depth > 0u) {
        item->flags |= QW_PDF_SEMANTIC_IMAGE_FLAG_FORM_SCOPE;
    }
    item->fill_alpha = ctx->state.fill_alpha;
    item->stroke_alpha = ctx->state.stroke_alpha;
    item->blend_mode = t08_strdup(ctx, ctx->state.blend_mode[0] != '\0'
                                          ? ctx->state.blend_mode
                                          : "Normal");
    item->oc_visible = 1;
    t08_set_geometry(ctx, item);
    ctx->count++;
    return item;
}

static uint32_t t08_occurrence(const SemanticCtx *ctx,
                               const QwPdfSemanticImage *item) {
    uint32_t count = 0u;
    size_t index;
    /* `item` is the last entry already appended by t08_add_item. */
    for (index = 0u; index + 1u < ctx->count; ++index) {
        const QwPdfSemanticImage *other = &ctx->items[index];
        if (other->kind != item->kind) {
            continue;
        }
        if (item->kind == QW_PDF_SEMANTIC_IMAGE_XOBJECT) {
            if (item->object_number != 0 || other->object_number != 0) {
                if (other->object_number == item->object_number &&
                    other->generation == item->generation) {
                    count++;
                }
            } else if (other->resource_name != NULL &&
                       item->resource_name != NULL &&
                       strcmp(other->resource_name, item->resource_name) == 0 &&
                       other->scope_object_number == item->scope_object_number &&
                       other->scope_generation == item->scope_generation) {
                count++;
            }
        } else if (other->inline_offset == item->inline_offset &&
                   other->scope_object_number == item->scope_object_number &&
                   other->scope_generation == item->scope_generation) {
            count++;
        }
    }
    return count;
}

/* ------------------------------------------------------------- images --- */

static void t08_read_xobject_image(SemanticCtx *ctx, QwPdfObj *image,
                                   const char *name,
                                   QwPdfSemanticImage *item) {
    QwPdfDocument *document = ctx->document;
    QwPdfObj *mask;
    QwPdfObj *smask;
    QwPdfObj *oc;
    QwPdfObj *color_space;
    int kind = 0;
    int components = 0;
    int has_oc = 0;

    item->kind = QW_PDF_SEMANTIC_IMAGE_XOBJECT;
    item->object_number = image->object_number;
    item->generation = image->generation;
    item->resource_name = t08_strdup(ctx, name);
    item->pixel_width = (uint32_t)qw_pdf_obj_int(
        document, t08_obj_get(document, image, "Width"), 0);
    item->pixel_height = (uint32_t)qw_pdf_obj_int(
        document, t08_obj_get(document, image, "Height"), 0);

    mask = qw_pdf_resolve(document, t08_obj_get(document, image, "ImageMask"));
    if (mask != NULL && mask->kind == QW_PDF_BOOL && mask->value.boolean) {
        item->is_image_mask = 1;
        item->flags |= QW_PDF_SEMANTIC_IMAGE_FLAG_IMAGE_MASK;
        item->bits_per_component = 1u;
    } else {
        item->bits_per_component = (uint32_t)qw_pdf_obj_int(
            document, t08_obj_get(document, image, "BitsPerComponent"), 8);
    }
    color_space = qw_pdf_resolve(
        document, t08_obj_get(document, image, "ColorSpace"));
    if (!item->is_image_mask) {
        components = qw_pdf_color_space_info(document, color_space, &kind);
        if (components == 0 && color_space != NULL &&
            color_space->kind == QW_PDF_ARRAY) {
            QwPdfObj *family = qw_pdf_resolve(
                document, qw_pdf_array_get(document, color_space, 0));
            if (t08_name_is(document, family, "Indexed")) {
                components = 1;
            }
        }
    }
    item->color_components = (uint32_t)(components > 0 ? components : 0);

    smask = qw_pdf_resolve(document, t08_obj_get(document, image, "SMask"));
    if (smask != NULL) {
        item->has_smask = 1;
        item->smask_object_number = smask->object_number;
        item->smask_generation = smask->generation;
        item->flags |= QW_PDF_SEMANTIC_IMAGE_FLAG_SOFT_MASK;
    } else if (ctx->state.gs_has_smask) {
        item->has_smask = 1;
        item->smask_object_number = ctx->state.gs_smask_object;
        item->smask_generation = ctx->state.gs_smask_generation;
        item->flags |= QW_PDF_SEMANTIC_IMAGE_FLAG_SOFT_MASK;
    }
    oc = t08_obj_get(document, image, "OC");
    if (oc != NULL) {
        item->has_oc = 1;
        item->flags |= QW_PDF_SEMANTIC_IMAGE_FLAG_OC;
        item->oc_visible = t08_oc_visible(document, oc, &has_oc);
        item->has_oc = has_oc;
        if (!has_oc) {
            item->flags &= ~QW_PDF_SEMANTIC_IMAGE_FLAG_OC;
        }
    }
}

static void t08_add_xobject_image(SemanticCtx *ctx, QwPdfObj *image,
                                  const char *name) {
    QwPdfSemanticImage *item = t08_add_item(ctx);
    if (item == NULL) {
        return;
    }
    t08_read_xobject_image(ctx, image, name, item);
    item->occurrence = t08_occurrence(ctx, item);
}

/* -------------------------------------------------------------- inline --- */

static uint32_t t08_inline_components(const char *name) {
    if (name == NULL) {
        return 0u;
    }
    if (strcmp(name, "G") == 0 || strcmp(name, "DeviceGray") == 0 ||
        strcmp(name, "CalGray") == 0) {
        return 1u;
    }
    if (strcmp(name, "RGB") == 0 || strcmp(name, "DeviceRGB") == 0 ||
        strcmp(name, "CalRGB") == 0) {
        return 3u;
    }
    if (strcmp(name, "CMYK") == 0 || strcmp(name, "DeviceCMYK") == 0) {
        return 4u;
    }
    return 0u;
}

static void t08_skip_ws(QwPdfContentLexer *lexer) {
    qw_pdf_skip_space(lexer);
}

/* Skips a balanced [...] array, honouring strings and nested dictionaries. */
static void t08_skip_array(QwPdfContentLexer *lexer) {
    int depth = 0;
    lexer->position++; /* '[' */
    depth = 1;
    while (lexer->position < lexer->size && depth > 0) {
        uint8_t c = lexer->data[lexer->position];
        if (c == '(') {
            uint8_t *raw = NULL;
            size_t size = 0u;
            if (!qw_pdf_read_literal(lexer, &raw, &size)) {
                return;
            }
            continue;
        }
        if (c == '<' && lexer->position + 1u < lexer->size &&
            lexer->data[lexer->position + 1u] == '<') {
            int dict_depth = 0;
            while (lexer->position < lexer->size) {
                if (lexer->data[lexer->position] == '<' &&
                    lexer->position + 1u < lexer->size &&
                    lexer->data[lexer->position + 1u] == '<') {
                    dict_depth++;
                    lexer->position += 2u;
                    continue;
                }
                if (lexer->data[lexer->position] == '>' &&
                    lexer->position + 1u < lexer->size &&
                    lexer->data[lexer->position + 1u] == '>') {
                    dict_depth--;
                    lexer->position += 2u;
                    if (dict_depth <= 0) {
                        break;
                    }
                    continue;
                }
                lexer->position++;
            }
            continue;
        }
        if (c == '<') {
            uint8_t *raw = NULL;
            size_t size = 0u;
            if (!qw_pdf_read_hex(lexer, &raw, &size)) {
                return;
            }
            continue;
        }
        if (c == '[') {
            depth++;
            lexer->position++;
            continue;
        }
        if (c == ']') {
            depth--;
            lexer->position++;
            continue;
        }
        lexer->position++;
    }
}

static void t08_parse_inline(QwPdfContentLexer *lexer, size_t bi_offset,
                             SemanticInline *out) {
    memset(out, 0, sizeof(*out));
    out->offset = bi_offset;
    for (;;) {
        char token[32];
        uint8_t c;
        size_t before;
        t08_skip_ws(lexer);
        if (lexer->position >= lexer->size) {
            out->has_error = 1;
            return;
        }
        before = lexer->position;
        c = lexer->data[lexer->position];
        if (c != '/') {
            if (qw_pdf_read_token_text(lexer, token, sizeof(token)) &&
                strcmp(token, "ID") == 0) {
                break;
            }
            if (c == '(' || c == '<' || c == '[') {
                if (c == '(') {
                    uint8_t *raw = NULL;
                    size_t size = 0u;
                    (void)qw_pdf_read_literal(lexer, &raw, &size);
                } else if (c == '[') {
                    t08_skip_array(lexer);
                } else {
                    uint8_t *raw = NULL;
                    size_t size = 0u;
                    (void)qw_pdf_read_hex(lexer, &raw, &size);
                }
            } else if (lexer->position == 0u ||
                       lexer->position == lexer->size) {
                out->has_error = 1;
                return;
            }
            if (lexer->position <= before) {
                lexer->position = before + 1u;
            }
            continue;
        }
        {
            const char *key = qw_pdf_read_name(lexer);
            const char *key_full = NULL;
            int is_bool = 0;
            int bool_value = 0;
            double number = 0.0;
            const char *name_value = NULL;
            int has_number = 0;
            int has_name = 0;
            int is_array = 0;
            if (key == NULL) {
                out->has_error = 1;
                return;
            }
            t08_skip_ws(lexer);
            if (lexer->position >= lexer->size) {
                out->has_error = 1;
                return;
            }
            c = lexer->data[lexer->position];
            if (c == '/') {
                name_value = qw_pdf_read_name(lexer);
                has_name = 1;
            } else if (c == '[') {
                t08_skip_array(lexer);
                is_array = 1;
            } else if (c == '<' && lexer->position + 1u < lexer->size &&
                       lexer->data[lexer->position + 1u] == '<') {
                int dict_depth = 0;
                while (lexer->position < lexer->size) {
                    if (lexer->data[lexer->position] == '<' &&
                        lexer->position + 1u < lexer->size &&
                        lexer->data[lexer->position + 1u] == '<') {
                        dict_depth++;
                        lexer->position += 2u;
                        continue;
                    }
                    if (lexer->data[lexer->position] == '>' &&
                        lexer->position + 1u < lexer->size &&
                        lexer->data[lexer->position + 1u] == '>') {
                        dict_depth--;
                        lexer->position += 2u;
                        if (dict_depth <= 0) {
                            break;
                        }
                        continue;
                    }
                    lexer->position++;
                }
            } else if ((c >= '0' && c <= '9') || c == '+' || c == '-' ||
                       c == '.') {
                has_number = qw_pdf_read_number(lexer, &number);
                if (!has_number) {
                    lexer->position++;
                }
            } else if (qw_pdf_read_token_text(lexer, token, sizeof(token))) {
                if (strcmp(token, "true") == 0) {
                    is_bool = 1;
                    bool_value = 1;
                } else if (strcmp(token, "false") == 0) {
                    is_bool = 1;
                    bool_value = 0;
                }
            }
            key_full = key;
            if (strcmp(key, "W") == 0 || strcmp(key, "Width") == 0) {
                if (has_number && number >= 0.0) {
                    out->width = (uint32_t)number;
                }
            } else if (strcmp(key, "H") == 0 || strcmp(key, "Height") == 0) {
                if (has_number && number >= 0.0) {
                    out->height = (uint32_t)number;
                }
            } else if (strcmp(key, "BPC") == 0 ||
                       strcmp(key, "BitsPerComponent") == 0) {
                if (has_number && number >= 0.0) {
                    out->bits = (uint32_t)number;
                }
            } else if (strcmp(key, "IM") == 0 || strcmp(key, "ImageMask") == 0) {
                if (is_bool) {
                    out->is_image_mask = bool_value;
                }
            } else if (strcmp(key, "CS") == 0 ||
                       strcmp(key, "ColorSpace") == 0) {
                if (has_name) {
                    out->components = t08_inline_components(name_value);
                } else if (is_array) {
                    out->components = 1u; /* Indexed or other array space */
                }
            }
            (void)key_full;
        }
    }
    /* One whitespace byte (CRLF counts as one EOL) separates ID from data. */
    if (lexer->position < lexer->size) {
        if (lexer->data[lexer->position] == '\r') {
            lexer->position++;
            if (lexer->position < lexer->size &&
                lexer->data[lexer->position] == '\n') {
                lexer->position++;
            }
        } else if (qw_pdf_is_space(lexer->data[lexer->position])) {
            lexer->position++;
        }
    }
    {
        size_t scan = lexer->position;
        size_t end = lexer->size;
        while (scan + 1u < lexer->size) {
            if (lexer->data[scan] == 'E' && lexer->data[scan + 1u] == 'I' &&
                scan > 0u && qw_pdf_is_space(lexer->data[scan - 1u]) &&
                (scan + 2u >= lexer->size ||
                 qw_pdf_is_space(lexer->data[scan + 2u]))) {
                end = scan + 2u;
                break;
            }
            scan++;
        }
        lexer->position = end < lexer->size ? end : lexer->size;
    }
}

static void t08_add_inline_image(SemanticCtx *ctx, const SemanticInline *inline_info) {
    QwPdfSemanticImage *item;
    if (inline_info->has_error) {
        return;
    }
    item = t08_add_item(ctx);
    if (item == NULL) {
        return;
    }
    item->kind = QW_PDF_SEMANTIC_IMAGE_INLINE;
    item->inline_offset = (uint64_t)inline_info->offset;
    item->inline_index = ctx->inline_total++;
    item->pixel_width = inline_info->width;
    item->pixel_height = inline_info->height;
    item->bits_per_component =
        inline_info->bits != 0u ? inline_info->bits
                                : (inline_info->is_image_mask ? 1u : 8u);
    item->is_image_mask = inline_info->is_image_mask;
    if (item->is_image_mask) {
        item->flags |= QW_PDF_SEMANTIC_IMAGE_FLAG_IMAGE_MASK;
    }
    item->color_components =
        inline_info->is_image_mask ? 0u : inline_info->components;
    item->occurrence = t08_occurrence(ctx, item);
}

/* -------------------------------------------------------------- forms --- */

static void t08_form_matrix(QwPdfDocument *document, QwPdfObj *form,
                            QwPdfLayoutMatrix *out) {
    QwPdfObj *matrix;
    int index;

    *out = t08_identity();
    matrix = qw_pdf_resolve(document, t08_obj_get(document, form, "Matrix"));
    if (matrix == NULL || matrix->kind != QW_PDF_ARRAY ||
        matrix->value.array.count != 6u) {
        return;
    }
    for (index = 0; index < 6; ++index) {
        double value = qw_pdf_obj_number(
            document,
            qw_pdf_array_get(document, matrix, (size_t)index),
            index == 0 || index == 3 ? 1.0 : 0.0);
        switch (index) {
        case 0: out->a = value; break;
        case 1: out->b = value; break;
        case 2: out->c = value; break;
        case 3: out->d = value; break;
        case 4: out->e = value; break;
        default: out->f = value; break;
        }
    }
}

static void t08_walk(SemanticCtx *ctx, const uint8_t *data, size_t size);

static void t08_handle_form(SemanticCtx *ctx, const char *name, QwPdfObj *form) {
    QwPdfDocument *document = ctx->document;
    QwPdfLayoutMatrix form_matrix;
    QwPdfLayoutMatrix ctm;
    QwPdfObj *resources;
    QwBuffer decoded;
    QwError error;
    uint8_t *content;
    SemanticState saved_state;
    size_t saved_stack;
    uint32_t saved_depth;
    SemanticScope *scope;
    int status;

    if (ctx->failed || name == NULL || form == NULL) {
        return;
    }
    if (ctx->scope_depth >= SEMANTIC_MAX_FORM_DEPTH) {
        return; /* K1 reports pdf/text/form_depth for the same limit */
    }
    qw_buffer_init(&decoded);
    qw_error_clear(&error);
    status = qw_pdf_stream_decode(document, form, &decoded, &error);
    if (status != QW_STATUS_OK || decoded.size == 0u) {
        qw_buffer_free(&decoded);
        return;
    }
    content = (uint8_t *)qw_arena_alloc(
        ctx->arena, decoded.size > 0u ? decoded.size : 1u, 1);
    if (content == NULL) {
        qw_buffer_free(&decoded);
        t08_fail(ctx, QW_STATUS_ERR_OUT_OF_MEMORY,
                 QW_PDF_SEMANTIC_ERROR_OUT_OF_MEMORY,
                 "cannot allocate Form content for image scan");
        return;
    }
    memcpy(content, decoded.data, decoded.size);
    {
        size_t content_size = decoded.size;
        qw_buffer_free(&decoded);

        t08_form_matrix(document, form, &form_matrix);
        ctm = t08_concat(&form_matrix, &ctx->state.ctm);
        resources = qw_pdf_resolve(
            document, t08_obj_get(document, form, "Resources"));
        if (resources == NULL) {
            resources = ctx->scopes[ctx->scope_depth].resources;
        }
        saved_state = ctx->state;
        saved_stack = ctx->stack_depth;
        saved_depth = ctx->scope_depth;
        ctx->scope_depth = saved_depth + 1u;
        scope = &ctx->scopes[ctx->scope_depth];
        memset(scope, 0, sizeof(*scope));
        scope->resources = resources;
        scope->kind = QW_PDF_LAYOUT_SCOPE_FORM_XOBJECT;
        scope->depth = saved_depth + 1u;
        scope->object_number = form->object_number;
        scope->generation = form->generation;
        scope->name = t08_strdup(ctx, name);
        ctx->state = saved_state;
        ctx->state.ctm = ctm;
        ctx->stack_depth = 0u;
        t08_walk(ctx, content, content_size);
        ctx->state = saved_state;
        ctx->stack_depth = saved_stack;
        ctx->scope_depth = saved_depth;
    }
}

static void t08_handle_do(SemanticCtx *ctx, const char *name) {
    QwPdfDocument *document = ctx->document;
    QwPdfObj *xobjects;
    QwPdfObj *object;
    const char *subtype;

    if (ctx->failed || name == NULL) {
        return;
    }
    xobjects = qw_pdf_resolve(
        document,
        qw_pdf_dict_get(document, ctx->scopes[ctx->scope_depth].resources,
                        "XObject"));
    if (xobjects == NULL || xobjects->kind != QW_PDF_DICT) {
        return;
    }
    object = qw_pdf_resolve(document, qw_pdf_dict_get(document, xobjects, name));
    if (object == NULL ||
        (object->kind != QW_PDF_DICT && object->kind != QW_PDF_STREAM)) {
        return;
    }
    subtype = qw_pdf_obj_name(document, t08_obj_get(document, object, "Subtype"));
    if (subtype == NULL) {
        return;
    }
    if (strcmp(subtype, "Image") == 0) {
        t08_add_xobject_image(ctx, object, name);
    } else if (strcmp(subtype, "Form") == 0) {
        t08_handle_form(ctx, name, object);
    }
}

/* ----------------------------------------------------------- graphics --- */

static void t08_apply_extgstate(SemanticCtx *ctx, const char *name) {
    QwPdfDocument *document = ctx->document;
    QwPdfObj *table;
    QwPdfObj *gs;
    QwPdfObj *value;
    const char *mode;

    if (name == NULL) {
        return;
    }
    table = qw_pdf_resolve(
        document,
        qw_pdf_dict_get(document, ctx->scopes[ctx->scope_depth].resources,
                        "ExtGState"));
    if (table == NULL || table->kind != QW_PDF_DICT) {
        return;
    }
    gs = qw_pdf_resolve(document, qw_pdf_dict_get(document, table, name));
    if (gs == NULL || gs->kind != QW_PDF_DICT) {
        return;
    }
    value = qw_pdf_resolve(document, qw_pdf_dict_get(document, gs, "ca"));
    if (value != NULL &&
        (value->kind == QW_PDF_INT || value->kind == QW_PDF_REAL)) {
        ctx->state.fill_alpha = t08_clamp_alpha(
            qw_pdf_obj_number(document, value, ctx->state.fill_alpha));
    }
    value = qw_pdf_resolve(document, qw_pdf_dict_get(document, gs, "CA"));
    if (value != NULL &&
        (value->kind == QW_PDF_INT || value->kind == QW_PDF_REAL)) {
        ctx->state.stroke_alpha = t08_clamp_alpha(
            qw_pdf_obj_number(document, value, ctx->state.stroke_alpha));
    }
    mode = qw_pdf_obj_name(
        document, qw_pdf_resolve(document, qw_pdf_dict_get(document, gs, "BM")));
    if (mode != NULL) {
        size_t length = strlen(mode);
        if (length >= sizeof(ctx->state.blend_mode)) {
            length = sizeof(ctx->state.blend_mode) - 1u;
        }
        memcpy(ctx->state.blend_mode, mode, length);
        ctx->state.blend_mode[length] = '\0';
    }
    value = qw_pdf_resolve(document, qw_pdf_dict_get(document, gs, "SMask"));
    if (value != NULL) {
        const char *smask_name = qw_pdf_obj_name(document, value);
        if (smask_name != NULL && strcmp(smask_name, "None") == 0) {
            ctx->state.gs_has_smask = 0;
            ctx->state.gs_smask_object = 0;
            ctx->state.gs_smask_generation = 0;
        } else if (value->kind == QW_PDF_DICT ||
                   value->kind == QW_PDF_STREAM) {
            ctx->state.gs_has_smask = 1;
            ctx->state.gs_smask_object = value->object_number;
            ctx->state.gs_smask_generation = value->generation;
        }
    }
}

/* ---------------------------------------------------------- interpreter --- */

typedef struct SemanticOperand {
    int kind; /* 0 number, 1 name, 2 other */
    double number;
    const char *name;
} SemanticOperand;

static int t08_skip_dict(QwPdfContentLexer *lexer) {
    int depth = 0;
    while (lexer->position < lexer->size) {
        uint8_t c = lexer->data[lexer->position];
        if (c == '(') {
            uint8_t *raw = NULL;
            size_t size = 0u;
            if (!qw_pdf_read_literal(lexer, &raw, &size)) {
                return 0;
            }
            continue;
        }
        if (c == '<' && lexer->position + 1u < lexer->size &&
            lexer->data[lexer->position + 1u] == '<') {
            depth++;
            lexer->position += 2u;
            continue;
        }
        if (c == '>' && lexer->position + 1u < lexer->size &&
            lexer->data[lexer->position + 1u] == '>') {
            depth--;
            lexer->position += 2u;
            if (depth <= 0) {
                return 1;
            }
            continue;
        }
        lexer->position++;
    }
    return 0;
}

static void t08_dispatch(SemanticCtx *ctx, const char *token,
                         const SemanticOperand *operands, size_t count) {
    if (ctx->failed) {
        return;
    }
    if (strcmp(token, "q") == 0) {
        if (ctx->stack_depth < 32u) {
            ctx->stack[ctx->stack_depth++] = ctx->state;
        }
        return;
    }
    if (strcmp(token, "Q") == 0) {
        if (ctx->stack_depth > 0u) {
            ctx->state = ctx->stack[--ctx->stack_depth];
        }
        return;
    }
    if (strcmp(token, "cm") == 0 && count >= 6u) {
        QwPdfLayoutMatrix m;
        size_t base = count - 6u;
        m.a = operands[base].number;
        m.b = operands[base + 1u].number;
        m.c = operands[base + 2u].number;
        m.d = operands[base + 3u].number;
        m.e = operands[base + 4u].number;
        m.f = operands[base + 5u].number;
        ctx->state.ctm = t08_concat(&m, &ctx->state.ctm);
        return;
    }
    if (strcmp(token, "gs") == 0 && count >= 1u &&
        operands[count - 1u].kind == 1) {
        t08_apply_extgstate(ctx, operands[count - 1u].name);
        return;
    }
    if (strcmp(token, "Do") == 0 && count >= 1u &&
        operands[count - 1u].kind == 1) {
        t08_handle_do(ctx, operands[count - 1u].name);
        return;
    }
}

static void t08_walk(SemanticCtx *ctx, const uint8_t *data, size_t size) {
    QwPdfContentLexer lexer;
    SemanticOperand operands[SEMANTIC_MAX_OPERANDS];
    size_t operand_count = 0u;
    size_t guard = 0u;

    lexer.data = data;
    lexer.size = size;
    lexer.position = 0u;
    lexer.arena = ctx->arena;
    while (lexer.position < lexer.size && guard < 2000000u && !ctx->failed) {
        uint8_t c;
        guard++;
        qw_pdf_skip_space(&lexer);
        if (lexer.position >= lexer.size) {
            break;
        }
        c = lexer.data[lexer.position];
        if (c == '(') {
            uint8_t *raw = NULL;
            size_t raw_size = 0u;
            if (!qw_pdf_read_literal(&lexer, &raw, &raw_size)) {
                break;
            }
            if (operand_count < SEMANTIC_MAX_OPERANDS) {
                operands[operand_count].kind = 2;
                operands[operand_count].number = 0.0;
                operands[operand_count].name = NULL;
                operand_count++;
            }
            continue;
        }
        if (c == '<' && lexer.position + 1u < lexer.size &&
            lexer.data[lexer.position + 1u] == '<') {
            if (!t08_skip_dict(&lexer)) {
                break;
            }
            continue;
        }
        if (c == '<') {
            uint8_t *raw = NULL;
            size_t raw_size = 0u;
            if (!qw_pdf_read_hex(&lexer, &raw, &raw_size)) {
                break;
            }
            if (operand_count < SEMANTIC_MAX_OPERANDS) {
                operands[operand_count].kind = 2;
                operands[operand_count].number = 0.0;
                operands[operand_count].name = NULL;
                operand_count++;
            }
            continue;
        }
        if (c == '[') {
            t08_skip_array(&lexer);
            if (operand_count < SEMANTIC_MAX_OPERANDS) {
                operands[operand_count].kind = 2;
                operands[operand_count].number = 0.0;
                operands[operand_count].name = NULL;
                operand_count++;
            }
            continue;
        }
        if (c == '/') {
            if (operand_count < SEMANTIC_MAX_OPERANDS) {
                operands[operand_count].kind = 1;
                operands[operand_count].number = 0.0;
                operands[operand_count].name = qw_pdf_read_name(&lexer);
                operand_count++;
            } else {
                (void)qw_pdf_read_name(&lexer);
            }
            continue;
        }
        if (c == '+' || c == '-' || c == '.' || (c >= '0' && c <= '9')) {
            double number = 0.0;
            if (!qw_pdf_read_number(&lexer, &number)) {
                lexer.position++;
                continue;
            }
            if (operand_count < SEMANTIC_MAX_OPERANDS) {
                operands[operand_count].kind = 0;
                operands[operand_count].number = number;
                operands[operand_count].name = NULL;
                operand_count++;
            }
            continue;
        }
        {
            char token[32];
            size_t token_offset = lexer.position;
            if (qw_pdf_read_token_text(&lexer, token, sizeof(token))) {
                if (strcmp(token, "BI") == 0) {
                    SemanticInline inline_info;
                    t08_parse_inline(&lexer, token_offset, &inline_info);
                    t08_add_inline_image(ctx, &inline_info);
                    operand_count = 0u;
                    continue;
                }
                t08_dispatch(ctx, token, operands, operand_count);
                operand_count = 0u;
            } else {
                lexer.position++;
            }
        }
    }
}

/* ---------------------------------------------------------------- entry --- */

int qw_pdf_semantic_scan_images(QwPdfDocument *document, const QwPdfPage *page,
                                QwArena *arena,
                                QwPdfSemanticImage **out_images,
                                size_t *out_count, QwError *error) {
    SemanticCtx ctx;
    SemanticScope *root;

    if (out_images == NULL || out_count == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_images = NULL;
    *out_count = 0u;
    if (document == NULL || page == NULL || arena == NULL) {
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_SEMANTIC_ERROR_INVALID_ARGUMENT,
                         "image scan requires document, page and arena");
        }
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(&ctx, 0, sizeof(ctx));
    ctx.document = document;
    ctx.arena = arena;
    ctx.state.ctm = t08_identity();
    ctx.state.fill_alpha = 1.0;
    ctx.state.stroke_alpha = 1.0;
    memcpy(ctx.state.blend_mode, "Normal", sizeof("Normal"));
    root = &ctx.scopes[0];
    root->resources = page->resources;
    root->kind = QW_PDF_LAYOUT_SCOPE_PAGE_CONTENT;
    root->depth = 0u;
    ctx.scope_depth = 0u;

    t08_walk(&ctx, page->content.data, page->content.size);
    if (ctx.failed) {
        if (error != NULL) {
            *error = ctx.error;
        }
        return ctx.status;
    }
    *out_images = ctx.items;
    *out_count = ctx.count;
    return QW_STATUS_OK;
}
