/*
 * T13 tagged-content / structure-tree analysis and /ActualText spans.
 *
 * Parses StructTreeRoot and the page's /ParentTree entry, collects the
 * structure elements that reference this page (plus their ancestors), compares
 * their MCIDs with the marked-content MCIDs seen by the content scan, records
 * structural conflicts with stable tokens, and copies marked-content and
 * structure-level /ActualText spans.
 *
 * Structural problems never abort the analysis and never remove text or
 * images: they are reported as conflicts while the page content stays intact.
 */

#include "pdf_page_analysis_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define T13_NO_NODE 0xFFFFFFFFu
#define T13_MAX_PARENT_MAP 4096u
#define T13_MAX_CONTENT_MCIDS 4096u

typedef struct T13StructNode {
    QwPdfObj *object;
    int64_t object_number;
    int64_t generation;
    uint32_t parent;           /* node index, T13_NO_NODE for a root child */
    uint32_t depth;
    char *tag;                 /* arena or NULL */
    char *actual_text;         /* arena or NULL (valid only) */
    int has_actual;
    int actual_valid;
    int from_parent_tree;
    int parsed;
    uint32_t *mcids;
    size_t mcid_count;
    size_t mcid_cap;
} T13StructNode;

typedef struct T13ParentMap {
    uint32_t mcid;
    uint32_t node;
    uint32_t from_parent_tree;
} T13ParentMap;

typedef struct T13ContentMcid {
    uint32_t mcid;
    uint32_t count;
    uint32_t scope;
} T13ContentMcid;

typedef struct T13StructCtx {
    QwPdfDocument *document;
    const QwPdfPage *page;
    QwArena *arena;
    QwPdfPageAnalysis *result;
    QwReport *report;
    const T13Scan *scan;
    uint32_t page_index;
    T13StructNode *nodes;
    size_t node_count;
    size_t node_cap;
    T13ParentMap *map;
    size_t map_count;
    size_t map_cap;
    int parent_mapping;
    uint32_t visits;
    int truncated;
    int failed;
} T13StructCtx;

/* --------------------------------------------------------------- helpers --- */

static void t13_struct_fail(T13StructCtx *ctx) {
    ctx->failed = 1;
}

static void t13_struct_warn(T13StructCtx *ctx, const char *code,
                            const char *message, const char *detail) {
    if (ctx->report != NULL) {
        (void)qw_report_add_warning(ctx->report, code, message, detail);
    }
}

static int t13_struct_conflict(T13StructCtx *ctx, QwPdfStructConflictKind kind,
                               const char *code, uint32_t mcid, uint32_t scope,
                               int64_t object_number, const char *detail) {
    QwPdfStructConflict conflict;
    int status;

    memset(&conflict, 0, sizeof(conflict));
    conflict.kind = kind;
    conflict.page_index = ctx->page_index;
    conflict.mcid = mcid;
    conflict.scope = scope;
    conflict.object_number = object_number;
    conflict.code = code;
    conflict.detail = detail != NULL ? detail : "";
    status = t13_result_add_conflict(ctx->result, &conflict, detail);
    if (status == QW_STATUS_ERR_RESOURCE_LIMIT) {
        return QW_STATUS_OK;
    }
    return status;
}

static int t13_node_add_mcid(T13StructCtx *ctx, T13StructNode *node,
                             uint32_t mcid) {
    int failed = 0;

    node->mcids = (uint32_t *)t13_arena_grow(
        ctx->arena, node->mcids, &node->mcid_cap, sizeof(*node->mcids),
        node->mcid_count + 1u, &failed);
    if (failed) {
        t13_struct_fail(ctx);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    node->mcids[node->mcid_count++] = mcid;
    return QW_STATUS_OK;
}

static uint32_t t13_node_find(T13StructCtx *ctx, QwPdfObj *object,
                              int64_t object_number, int64_t generation) {
    size_t index;

    for (index = ctx->node_count; index > 0u; --index) {
        T13StructNode *node = &ctx->nodes[index - 1u];
        if (object != NULL && node->object == object) {
            return (uint32_t)(index - 1u);
        }
        if (object_number != 0 && node->object_number == object_number &&
            node->generation == generation) {
            return (uint32_t)(index - 1u);
        }
    }
    return T13_NO_NODE;
}

static int t13_node_is_ancestor(const T13StructCtx *ctx, uint32_t node,
                                uint32_t candidate) {
    uint32_t guard = 0u;

    while (node != T13_NO_NODE && guard < T13_MAX_STRUCT_DEPTH + 2u) {
        if (node == candidate) {
            return 1;
        }
        node = ctx->nodes[node].parent;
        guard++;
    }
    return 0;
}

static void t13_map_add(T13StructCtx *ctx, uint32_t mcid, uint32_t node,
                        uint32_t from_parent_tree) {
    size_t index;
    int failed = 0;

    for (index = 0u; index < ctx->map_count; ++index) {
        if (ctx->map[index].mcid == mcid) {
            if (from_parent_tree && !ctx->map[index].from_parent_tree) {
                ctx->map[index].node = node;
                ctx->map[index].from_parent_tree = 1u;
            }
            return;
        }
    }
    if (ctx->map_count >= T13_MAX_PARENT_MAP) {
        return;
    }
    ctx->map = (T13ParentMap *)t13_arena_grow(
        ctx->arena, ctx->map, &ctx->map_cap, sizeof(*ctx->map),
        ctx->map_count + 1u, &failed);
    if (failed) {
        t13_struct_fail(ctx);
        return;
    }
    ctx->map[ctx->map_count].mcid = mcid;
    ctx->map[ctx->map_count].node = node;
    ctx->map[ctx->map_count].from_parent_tree = from_parent_tree ? 1u : 0u;
    ctx->map_count++;
}

static int t13_map_find(const T13StructCtx *ctx, uint32_t mcid,
                        uint32_t *out_node) {
    size_t index;

    for (index = 0u; index < ctx->map_count; ++index) {
        if (ctx->map[index].mcid == mcid) {
            if (out_node != NULL) {
                *out_node = ctx->map[index].node;
            }
            return ctx->map[index].from_parent_tree;
        }
    }
    return -1;
}

/* --------------------------------------------------------------- parsing --- */

static int t13_struct_parse_element(T13StructCtx *ctx, QwPdfObj *object,
                                    uint32_t parent, uint32_t depth);

static int t13_struct_is_struct_element(QwPdfDocument *document, QwPdfObj *obj) {
    QwPdfObj *value;
    obj = qw_pdf_resolve(document, obj);
    if (obj == NULL || obj->kind != QW_PDF_DICT) {
        return 0;
    }
    value = qw_pdf_dict_get(document, obj, "S");
    if (value != NULL) {
        return 1;
    }
    value = qw_pdf_dict_get(document, obj, "K");
    if (value != NULL) {
        return 1;
    }
    return 0;
}

static int t13_struct_parse_kid(T13StructCtx *ctx, QwPdfObj *kid,
                                uint32_t node_index, uint32_t depth) {
    QwPdfDocument *document = ctx->document;
    QwPdfObj *resolved;
    QwPdfObj *mcid_obj;

    if (ctx->failed) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    resolved = qw_pdf_resolve(document, kid);
    if (resolved == NULL) {
        return QW_STATUS_OK;
    }
    if (resolved->kind == QW_PDF_INT || resolved->kind == QW_PDF_REAL) {
        long long value = qw_pdf_obj_int(document, resolved, -1);
        if (value < 0 || value > (long long)T13_MAX_MCID) {
            return t13_struct_conflict(
                ctx, QW_PDF_STRUCT_CONFLICT_KID_INVALID,
                QW_PDF_STRUCT_CONFLICT_CODE_KID_INVALID, T13_NO_MCID, 0u,
                ctx->nodes[node_index].object_number,
                "MCID outside the supported range");
        }
        return t13_node_add_mcid(ctx, &ctx->nodes[node_index],
                                 (uint32_t)value);
    }
    if (resolved->kind == QW_PDF_ARRAY) {
        size_t index;
        for (index = 0u; index < resolved->value.array.count; ++index) {
            int status = t13_struct_parse_kid(
                ctx, qw_pdf_array_get(document, resolved, index), node_index,
                depth);
            if (status != QW_STATUS_OK) {
                return status;
            }
        }
        return QW_STATUS_OK;
    }
    if (resolved->kind != QW_PDF_DICT) {
        return t13_struct_conflict(
            ctx, QW_PDF_STRUCT_CONFLICT_KID_INVALID,
            QW_PDF_STRUCT_CONFLICT_CODE_KID_INVALID, T13_NO_MCID, 0u,
            ctx->nodes[node_index].object_number,
            "unsupported structure kid type");
    }
    mcid_obj = qw_pdf_resolve(document, qw_pdf_dict_get(document, resolved, "MCID"));
    if (mcid_obj != NULL) {
        QwPdfObj *pg = qw_pdf_resolve(document,
                                      qw_pdf_dict_get(document, resolved, "Pg"));
        long long value;
        if (pg != NULL && pg != ctx->page->dict) {
            if (!(pg->object_number != 0 && ctx->page->dict != NULL &&
                  pg->object_number == ctx->page->dict->object_number)) {
                return QW_STATUS_OK; /* another page's marked content */
            }
        }
        value = qw_pdf_obj_int(document, mcid_obj, -1);
        if (value < 0 || value > (long long)T13_MAX_MCID) {
            return t13_struct_conflict(
                ctx, QW_PDF_STRUCT_CONFLICT_KID_INVALID,
                QW_PDF_STRUCT_CONFLICT_CODE_KID_INVALID, T13_NO_MCID, 0u,
                ctx->nodes[node_index].object_number,
                "MCID outside the supported range");
        }
        return t13_node_add_mcid(ctx, &ctx->nodes[node_index],
                                 (uint32_t)value);
    }
    if (qw_pdf_dict_get(document, resolved, "Obj") != NULL) {
        return QW_STATUS_OK; /* object reference (OBJR), not an MCID */
    }
    if (t13_struct_is_struct_element(document, resolved)) {
        return t13_struct_parse_element(ctx, resolved, node_index, depth + 1u);
    }
    return t13_struct_conflict(
        ctx, QW_PDF_STRUCT_CONFLICT_KID_INVALID,
        QW_PDF_STRUCT_CONFLICT_CODE_KID_INVALID, T13_NO_MCID, 0u,
        ctx->nodes[node_index].object_number,
        "structure kid is neither an MCID, an object reference nor an element");
}

static int t13_struct_parse_element(T13StructCtx *ctx, QwPdfObj *object,
                                    uint32_t parent, uint32_t depth) {
    QwPdfDocument *document = ctx->document;
    QwPdfObj *resolved;
    QwPdfObj *value;
    T13StructNode *node;
    uint32_t node_index;
    int failed = 0;

    if (ctx->failed) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    resolved = qw_pdf_resolve(document, object);
    if (resolved == NULL || resolved->kind != QW_PDF_DICT) {
        return QW_STATUS_OK;
    }
    if (depth > T13_MAX_STRUCT_DEPTH) {
        ctx->truncated = 1;
        t13_struct_warn(ctx, QW_PDF_PAGE_ANALYSIS_WARN_STRUCTURE_LIMIT,
                        "structure tree depth exceeds the analysis limit", NULL);
        return t13_struct_conflict(
            ctx, QW_PDF_STRUCT_CONFLICT_DEPTH_LIMIT,
            QW_PDF_STRUCT_CONFLICT_CODE_DEPTH_LIMIT, T13_NO_MCID, 0u,
            resolved->object_number, "structure tree depth limit");
    }
    ctx->visits++;
    if (ctx->visits > T13_MAX_STRUCT_VISITS) {
        ctx->truncated = 1;
        t13_struct_warn(ctx, QW_PDF_PAGE_ANALYSIS_WARN_STRUCTURE_LIMIT,
                        "structure tree size exceeds the analysis limit", NULL);
        return QW_STATUS_OK;
    }
    node_index = t13_node_find(ctx, resolved, resolved->object_number,
                               resolved->generation);
    if (node_index != T13_NO_NODE) {
        if (t13_node_is_ancestor(ctx, parent, node_index)) {
            return t13_struct_conflict(
                ctx, QW_PDF_STRUCT_CONFLICT_CYCLE,
                QW_PDF_STRUCT_CONFLICT_CODE_CYCLE, T13_NO_MCID, 0u,
                resolved->object_number,
                "structure element is its own ancestor");
        }
        if (ctx->nodes[node_index].parsed) {
            return QW_STATUS_OK;
        }
    }
    if (node_index == T13_NO_NODE) {
        ctx->nodes = (T13StructNode *)t13_arena_grow(
            ctx->arena, ctx->nodes, &ctx->node_cap, sizeof(*ctx->nodes),
            ctx->node_count + 1u, &failed);
        if (failed) {
            t13_struct_fail(ctx);
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        node_index = (uint32_t)ctx->node_count;
        node = &ctx->nodes[ctx->node_count++];
        memset(node, 0, sizeof(*node));
        node->object = resolved;
        node->object_number = resolved->object_number;
        node->generation = resolved->generation;
        node->parent = parent;
        node->depth = depth;
        value = qw_pdf_resolve(document,
                               qw_pdf_dict_get(document, resolved, "S"));
        if (value != NULL && value->kind == QW_PDF_NAME) {
            node->tag = t13_arena_strdup(ctx->arena, value->value.name);
            if (node->tag == NULL) {
                t13_struct_fail(ctx);
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
        }
        value = qw_pdf_dict_get(document, resolved, "ActualText");
        if (value != NULL) {
            QwPdfObj *actual = qw_pdf_resolve(document, value);
            node->has_actual = 1;
            if (actual != NULL && actual->kind == QW_PDF_STRING) {
                node->actual_text = t13_decode_text(
                    ctx->arena, actual->value.string.data,
                    actual->value.string.size, &node->actual_valid);
            }
            if (!node->actual_valid) {
                int status = t13_struct_conflict(
                    ctx, QW_PDF_STRUCT_CONFLICT_ACTUALTEXT_INVALID,
                    QW_PDF_STRUCT_CONFLICT_CODE_ACTUALTEXT_INVALID, T13_NO_MCID,
                    0u, resolved->object_number,
                    "structure /ActualText is not a decodable text string");
                if (status != QW_STATUS_OK) {
                    return status;
                }
            }
        }
    }
    ctx->nodes[node_index].parsed = 1;
    node = &ctx->nodes[node_index];
    value = qw_pdf_dict_get(document, resolved, "K");
    if (value != NULL) {
        QwPdfObj *kids = qw_pdf_resolve(document, value);
        if (kids != NULL && kids->kind == QW_PDF_ARRAY) {
            size_t index;
            for (index = 0u; index < kids->value.array.count; ++index) {
                int status = t13_struct_parse_kid(
                    ctx, qw_pdf_array_get(document, kids, index), node_index,
                    depth);
                if (status != QW_STATUS_OK) {
                    return status;
                }
            }
        } else {
            int status = t13_struct_parse_kid(ctx, value, node_index, depth);
            if (status != QW_STATUS_OK) {
                return status;
            }
        }
    }
    return QW_STATUS_OK;
}

/* ------------------------------------------------------ number tree lookup --- */

static QwPdfObj *t13_numtree_lookup(QwPdfDocument *document, QwPdfObj *node,
                                    long long key, unsigned depth) {
    QwPdfObj *nums;
    QwPdfObj *kids;

    node = qw_pdf_resolve(document, node);
    if (node == NULL || depth > 32u) {
        return NULL;
    }
    if (node->kind == QW_PDF_ARRAY) {
        if (key >= 0 && (unsigned long long)key < node->value.array.count) {
            return qw_pdf_resolve(document,
                                  qw_pdf_array_get(document, node,
                                                   (size_t)key));
        }
        return NULL;
    }
    if (node->kind != QW_PDF_DICT) {
        return NULL;
    }
    nums = qw_pdf_resolve(document, qw_pdf_dict_get(document, node, "Nums"));
    if (nums != NULL && nums->kind == QW_PDF_ARRAY) {
        size_t index;
        for (index = 0u; index + 1u < nums->value.array.count; index += 2u) {
            QwPdfObj *entry_key = qw_pdf_resolve(
                document, qw_pdf_array_get(document, nums, index));
            long long entry = qw_pdf_obj_int(document, entry_key, -1);
            if (entry == key) {
                return qw_pdf_resolve(
                    document,
                    qw_pdf_array_get(document, nums, index + 1u));
            }
        }
    }
    kids = qw_pdf_resolve(document, qw_pdf_dict_get(document, node, "Kids"));
    if (kids != NULL && kids->kind == QW_PDF_ARRAY) {
        size_t index;
        for (index = 0u; index < kids->value.array.count; ++index) {
            QwPdfObj *kid = qw_pdf_resolve(
                document, qw_pdf_array_get(document, kids, index));
            QwPdfObj *limits;
            if (kid == NULL || kid->kind != QW_PDF_DICT) {
                continue;
            }
            limits = qw_pdf_resolve(document,
                                    qw_pdf_dict_get(document, kid, "Limits"));
            if (limits != NULL && limits->kind == QW_PDF_ARRAY &&
                limits->value.array.count >= 2u) {
                long long lo = qw_pdf_obj_int(
                    document, qw_pdf_array_get(document, limits, 0u), -1);
                long long hi = qw_pdf_obj_int(
                    document, qw_pdf_array_get(document, limits, 1u), -1);
                if (key < lo || key > hi) {
                    continue;
                }
            }
            {
                QwPdfObj *found =
                    t13_numtree_lookup(document, kid, key, depth + 1u);
                if (found != NULL) {
                    return found;
                }
            }
        }
    }
    return NULL;
}

/* ------------------------------------------------------------ page mapping --- */

static int t13_content_mcid_add(T13StructCtx *ctx, T13ContentMcid **list,
                                size_t *count, size_t *cap, uint32_t mcid,
                                uint32_t scope) {
    size_t index;
    int failed = 0;

    for (index = 0u; index < *count; ++index) {
        if ((*list)[index].mcid == mcid) {
            (*list)[index].count++;
            return QW_STATUS_OK;
        }
    }
    if (*count >= T13_MAX_CONTENT_MCIDS) {
        return QW_STATUS_OK;
    }
    *list = (T13ContentMcid *)t13_arena_grow(
        ctx->arena, *list, cap, sizeof(**list), *count + 1u, &failed);
    if (failed) {
        t13_struct_fail(ctx);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    (*list)[*count].mcid = mcid;
    (*list)[*count].count = 1u;
    (*list)[*count].scope = scope;
    (*count)++;
    return QW_STATUS_OK;
}

static int t13_content_mcid_find(const T13ContentMcid *list, size_t count,
                                 uint32_t mcid) {
    size_t index;
    for (index = 0u; index < count; ++index) {
        if (list[index].mcid == mcid) {
            return (int)index;
        }
    }
    return -1;
}

static int t13_node_has_mcid(const T13StructNode *node, uint32_t mcid) {
    size_t index;
    for (index = 0u; index < node->mcid_count; ++index) {
        if (node->mcids[index] == mcid) {
            return 1;
        }
    }
    return 0;
}

/* --------------------------------------------------------------- selection --- */

static int t13_select_node(T13StructCtx *ctx, uint32_t node,
                           uint8_t *selected) {
    uint32_t guard = 0u;

    while (node != T13_NO_NODE && guard <= T13_MAX_STRUCT_DEPTH + 2u) {
        if (selected[node]) {
            break;
        }
        selected[node] = 1u;
        node = ctx->nodes[node].parent;
        guard++;
    }
    return QW_STATUS_OK;
}

/* --------------------------------------------------------------- analyze --- */

static void t13_copy_marked_actuals(T13StructCtx *ctx, int *status) {
    size_t index;

    for (index = 0u; index < ctx->scan->actual_count; ++index) {
        const T13ActualSpan *src = &ctx->scan->actuals[index];
        QwPdfActualTextSpan span;
        memset(&span, 0, sizeof(span));
        span.scope = src->scope;
        span.mcid = src->mcid;
        span.source_flags = src->source_flags;
        span.content_start = src->content_start;
        span.content_end = src->content_end;
        span.tag = src->tag;
        span.text = src->text != NULL ? src->text : "";
        *status = t13_result_add_actual(ctx->result, &span);
        if (*status != QW_STATUS_OK) {
            return;
        }
    }
}

int t13_structure_analyze(QwPdfPageAnalysis *result, QwPdfDocument *document,
                          const QwPdfPage *page, uint32_t page_index,
                          QwArena *arena, QwReport *report,
                          const T13Scan *scan, QwError *error) {
    T13StructCtx ctx;
    QwPdfObj *root;
    QwPdfObj *struct_root;
    QwPdfObj *parents_obj;
    QwPdfObj *struct_parents_obj;
    QwPdfObj *entry = NULL;
    T13ContentMcid *content = NULL;
    size_t content_count = 0u;
    size_t content_cap = 0u;
    uint8_t *selected = NULL;
    uint32_t *selected_order = NULL;
    size_t selected_count = 0u;
    uint32_t *temp_to_result = NULL;
    int parent_tree_found = 0;
    int struct_parents = -1;
    int status = QW_STATUS_OK;
    size_t index;

    memset(&ctx, 0, sizeof(ctx));
    ctx.document = document;
    ctx.page = page;
    ctx.arena = arena;
    ctx.result = result;
    ctx.report = report;
    ctx.scan = scan;
    ctx.page_index = page_index;

    /* Copy marked-content /ActualText spans first so that their 1-based scan
     * index maps to the same 1-based result index. */
    t13_copy_marked_actuals(&ctx, &status);
    if (status != QW_STATUS_OK) {
        if (error != NULL) {
            qw_error_set(error, status,
                         status == QW_STATUS_ERR_RESOURCE_LIMIT
                             ? QW_PDF_PAGE_ANALYSIS_ERROR_LIMIT
                             : QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                         status == QW_STATUS_ERR_RESOURCE_LIMIT
                             ? "too many /ActualText spans for one page"
                             : "cannot copy marked-content /ActualText spans");
        }
        return status;
    }
    if (scan->actual_invalid > 0u) {
        char detail[96];
        snprintf(detail, sizeof(detail),
                 "%u /ActualText string(s) were invalid and ignored",
                 (unsigned)scan->actual_invalid);
        status = t13_struct_conflict(
            &ctx, QW_PDF_STRUCT_CONFLICT_ACTUALTEXT_INVALID,
            QW_PDF_STRUCT_CONFLICT_CODE_ACTUALTEXT_INVALID, T13_NO_MCID, 0u, 0,
            detail);
        if (status != QW_STATUS_OK) {
            if (error != NULL) {
                qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                             QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                             "cannot record /ActualText conflict");
            }
            return status;
        }
    }

    /* Collect unique content MCIDs with occurrence counts. */
    for (index = 0u; index < scan->mcid_count; ++index) {
        const T13McidOcc *occ = &scan->mcids[index];
        status = t13_content_mcid_add(&ctx, &content, &content_count,
                                      &content_cap, occ->mcid, occ->scope);
        if (status != QW_STATUS_OK) {
            if (error != NULL) {
                qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                             QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                             "cannot summarise marked-content IDs");
            }
            return status;
        }
        if (occ->mcid == T13_NO_MCID) {
            continue;
        }
    }

    root = qw_pdf_resolve(document, document->root);
    struct_root = qw_pdf_resolve(
        document, root != NULL
                      ? qw_pdf_dict_get(document, root, "StructTreeRoot")
                      : NULL);
    if (struct_root == NULL || struct_root->kind != QW_PDF_DICT) {
        /* Untagged page: content MCIDs (if any) are conflicts. */
        for (index = 0u; index < content_count; ++index) {
            if (content[index].mcid == T13_NO_MCID) {
                continue;
            }
            status = t13_struct_conflict(
                &ctx, QW_PDF_STRUCT_CONFLICT_MCID_UNTAGGED,
                QW_PDF_STRUCT_CONFLICT_CODE_UNTAGGED, content[index].mcid,
                content[index].scope, 0,
                "marked-content MCID has no structure tree");
            if (status != QW_STATUS_OK) {
                if (error != NULL) {
                    qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                 QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                                 "cannot record MCID conflict");
                }
                return status;
            }
        }
        result->structure_tree = 0;
        result->page_tagged = 0;
        return QW_STATUS_OK;
    }
    result->structure_tree = 1;
    result->mcid_parent_mismatch =
        (uint8_t *)calloc((size_t)T13_MAX_MCID + 1u, 1u);
    if (result->mcid_parent_mismatch == NULL) {
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                         QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                         "cannot allocate the MCID parent index");
        }
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }

    /* Traverse the full structure tree. */
    {
        QwPdfObj *kids = qw_pdf_resolve(
            document, qw_pdf_dict_get(document, struct_root, "K"));
        if (kids != NULL && kids->kind == QW_PDF_ARRAY) {
            for (index = 0u; index < kids->value.array.count; ++index) {
                status = t13_struct_parse_element(
                    &ctx, qw_pdf_array_get(document, kids, index), T13_NO_NODE,
                    0u);
                if (status != QW_STATUS_OK) {
                    break;
                }
            }
        } else if (kids != NULL) {
            status = t13_struct_parse_element(&ctx, kids, T13_NO_NODE, 0u);
        }
    }
    if (ctx.truncated) {
        result->structure_truncated = 1;
    }
    if (status != QW_STATUS_OK || ctx.failed) {
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                         QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                         "cannot build the structure tree");
        }
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }

    /* Page -> structure element mapping through /StructParents + /ParentTree. */
    struct_parents_obj = qw_pdf_resolve(
        document, qw_pdf_dict_get(document, page->dict, "StructParents"));
    if (struct_parents_obj != NULL &&
        (struct_parents_obj->kind == QW_PDF_INT ||
         struct_parents_obj->kind == QW_PDF_REAL)) {
        long long value = qw_pdf_obj_int(document, struct_parents_obj, -1);
        if (value >= 0 && value <= 0x7FFFFFFFLL) {
            struct_parents = (int)value;
        }
    }
    if (struct_parents >= 0) {
        parents_obj = qw_pdf_resolve(
            document, qw_pdf_dict_get(document, struct_root, "ParentTree"));
        if (parents_obj == NULL) {
            status = t13_struct_conflict(
                &ctx, QW_PDF_STRUCT_CONFLICT_PARENT_TREE_MISSING,
                QW_PDF_STRUCT_CONFLICT_CODE_PARENT_TREE_MISSING, T13_NO_MCID,
                0u, struct_root->object_number,
                "/StructTreeRoot has no /ParentTree");
            if (status != QW_STATUS_OK) {
                if (error != NULL) {
                    qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                 QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                                 "cannot record parent tree conflict");
                }
                return status;
            }
        } else {
            parent_tree_found = 1;
            entry = t13_numtree_lookup(document, parents_obj,
                                       (long long)struct_parents, 0u);
            if (entry == NULL) {
                status = t13_struct_conflict(
                    &ctx, QW_PDF_STRUCT_CONFLICT_PARENT_ENTRY_MISSING,
                    QW_PDF_STRUCT_CONFLICT_CODE_PARENT_ENTRY_MISSING,
                    T13_NO_MCID, 0u, struct_root->object_number,
                    "no /ParentTree entry for the page's /StructParents");
                if (status != QW_STATUS_OK) {
                    if (error != NULL) {
                        qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                     QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                                     "cannot record parent entry conflict");
                    }
                    return status;
                }
            } else {
                ctx.parent_mapping = 1;
                if (entry->kind == QW_PDF_ARRAY) {
                    size_t slot;
                    for (slot = 0u; slot < entry->value.array.count; ++slot) {
                        QwPdfObj *element = qw_pdf_resolve(
                            document,
                            qw_pdf_array_get(document, entry, slot));
                        uint32_t node;
                        if (slot > (size_t)T13_MAX_MCID) {
                            break;
                        }
                        if (element == NULL) {
                            continue;
                        }
                        if (element->kind != QW_PDF_DICT) {
                            continue;
                        }
                        node = t13_node_find(&ctx, element,
                                             element->object_number,
                                             element->generation);
                        if (node == T13_NO_NODE) {
                            status = t13_struct_conflict(
                                &ctx,
                                QW_PDF_STRUCT_CONFLICT_PARENT_ENTRY_MISSING,
                                QW_PDF_STRUCT_CONFLICT_CODE_PARENT_ENTRY_MISSING,
                                (uint32_t)slot, 0u,
                                element->object_number,
                                "ParentTree entry references an element outside "
                                "the structure tree");
                            if (status != QW_STATUS_OK) {
                                break;
                            }
                            continue;
                        }
                        ctx.nodes[node].from_parent_tree = 1;
                        t13_map_add(&ctx, (uint32_t)slot, node, 1u);
                        if (ctx.failed) {
                            break;
                        }
                    }
                } else if (entry->kind == QW_PDF_DICT) {
                    uint32_t node = t13_node_find(
                        &ctx, entry, entry->object_number, entry->generation);
                    if (node != T13_NO_NODE) {
                        ctx.nodes[node].from_parent_tree = 1;
                        t13_map_add(&ctx, 0u, node, 1u);
                    }
                }
                if (ctx.failed) {
                    if (error != NULL) {
                        qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                     QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                                     "cannot map parent-tree elements");
                    }
                    return QW_STATUS_ERR_OUT_OF_MEMORY;
                }
            }
        }
    } else if (content_count > 0u) {
        /* Tagged content without /StructParents: fall back to matching MCIDs
         * in the whole tree and report the missing page mapping. */
        status = t13_struct_conflict(
            &ctx, QW_PDF_STRUCT_CONFLICT_PAGE_STRUCT_PARENTS_MISSING,
            QW_PDF_STRUCT_CONFLICT_CODE_PAGE_STRUCT_PARENTS_MISSING,
            T13_NO_MCID, 0u, page->dict != NULL ? page->dict->object_number : 0,
            "page has marked content but no /StructParents");
        if (status != QW_STATUS_OK) {
            if (error != NULL) {
                qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                             QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                             "cannot record page structure conflict");
            }
            return status;
        }
        for (index = 0u; index < ctx.node_count; ++index) {
            size_t child;
            for (child = 0u; child < ctx.nodes[index].mcid_count; ++child) {
                uint32_t mcid = ctx.nodes[index].mcids[child];
                if (t13_content_mcid_find(content, content_count, mcid) >= 0 &&
                    t13_map_find(&ctx, mcid, NULL) < 0) {
                    t13_map_add(&ctx, mcid, (uint32_t)index, 0u);
                    if (ctx.failed) {
                        break;
                    }
                }
            }
            if (ctx.failed) {
                break;
            }
        }
        if (ctx.failed) {
            if (error != NULL) {
                qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                             QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                             "cannot map fallback structure elements");
            }
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
    }

    /* Select mapped nodes + ancestors. */
    if (ctx.node_count > 0u) {
        selected = (uint8_t *)qw_arena_zalloc(arena, ctx.node_count, 1u);
        selected_order = (uint32_t *)qw_arena_zalloc(
            arena, ctx.node_count * sizeof(*selected_order), 8u);
        temp_to_result = (uint32_t *)qw_arena_zalloc(
            arena, ctx.node_count * sizeof(*temp_to_result), 8u);
        if (selected == NULL || selected_order == NULL ||
            temp_to_result == NULL) {
            if (error != NULL) {
                qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                             QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                             "cannot allocate structure selection");
            }
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        for (index = 0u; index < ctx.node_count; ++index) {
            temp_to_result[index] = T13_NO_NODE;
        }
        for (index = 0u; index < ctx.map_count; ++index) {
            t13_select_node(&ctx, ctx.map[index].node, selected);
        }
        for (index = 0u; index < ctx.node_count; ++index) {
            if (selected[index]) {
                selected_order[selected_count++] = (uint32_t)index;
            }
        }
    }
    result->page_tagged = (selected_count > 0u || ctx.parent_mapping) ? 1 : 0;

    /* Copy selected elements into the result in DFS order. */
    for (index = 0u; index < selected_count; ++index) {
        uint32_t temp_index = selected_order[index];
        T13StructNode *node = &ctx.nodes[temp_index];
        QwPdfStructElement element;
        uint32_t ordinal = (uint32_t)(index + 1u);
        size_t child;
        memset(&element, 0, sizeof(element));
        element.ordinal = ordinal;
        element.parent = 0u;
        if (node->parent != T13_NO_NODE) {
            uint32_t parent_result = temp_to_result[node->parent];
            if (parent_result != T13_NO_NODE) {
                element.parent = parent_result + 1u;
            }
        }
        element.depth = node->depth;
        if (node->from_parent_tree) {
            element.flags |= QW_PDF_ELEMENT_FLAG_FROM_PARENT_TREE;
        }
        if (node->actual_text != NULL) {
            element.flags |= QW_PDF_ELEMENT_FLAG_HAS_ACTUAL_TEXT;
        }
        if (node->tag == NULL) {
            element.flags |= QW_PDF_ELEMENT_FLAG_MISSING_TAG;
        }
        element.mcid_offset = (uint32_t)result->element_mcid_count;
        element.mcid_count = (uint32_t)node->mcid_count;
        element.tag = node->tag;
        element.actual_text = node->actual_text;
        element.object_number = node->object_number;
        element.generation = node->generation;
        for (child = 0u; child < node->mcid_count; ++child) {
            status = t13_result_add_element_mcid(result, node->mcids[child]);
            if (status != QW_STATUS_OK) {
                if (error != NULL) {
                    qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                 QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                                 "cannot copy structure MCIDs");
                }
                return status;
            }
        }
        status = t13_result_add_element(result, &element,
                                        &temp_to_result[temp_index]);
        if (status != QW_STATUS_OK) {
            if (error != NULL) {
                qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                             QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                             "cannot copy structure element");
            }
            return status;
        }
        if (node->tag == NULL) {
            status = t13_struct_conflict(
                &ctx, QW_PDF_STRUCT_CONFLICT_ELEMENT_MISSING_TAG,
                QW_PDF_STRUCT_CONFLICT_CODE_ELEMENT_MISSING_TAG, T13_NO_MCID,
                0u, node->object_number, "structure element has no /S tag");
            if (status != QW_STATUS_OK) {
                if (error != NULL) {
                    qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                 QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                                 "cannot record element tag conflict");
                }
                return status;
            }
        }
    }

    /* Structure-level /ActualText spans, one per element that has one. */
    result->element_actual_span = (uint32_t *)calloc(
        result->element_count > 0u ? result->element_count : 1u,
        sizeof(*result->element_actual_span));
    if (result->element_actual_span == NULL) {
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                         QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                         "cannot allocate structure /ActualText mapping");
        }
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (index = 0u; index < selected_count; ++index) {
        T13StructNode *node = &ctx.nodes[selected_order[index]];
        QwPdfStructElement *element = &result->elements[index];
        if (node->actual_text != NULL && node->actual_valid) {
            QwPdfActualTextSpan span;
            memset(&span, 0, sizeof(span));
            span.scope = QW_PDF_LAYOUT_NO_SCOPE;
            span.mcid = node->mcid_count > 0u ? node->mcids[0] : T13_NO_MCID;
            span.source_flags = QW_PDF_ACTUAL_TEXT_FLAG_STRUCTURE_ELEMENT;
            span.struct_element = element->ordinal;
            span.tag = node->tag;
            span.text = node->actual_text;
            status = t13_result_add_actual(result, &span);
            if (status != QW_STATUS_OK) {
                if (error != NULL) {
                    qw_error_set(error, status,
                                 status == QW_STATUS_ERR_RESOURCE_LIMIT
                                     ? QW_PDF_PAGE_ANALYSIS_ERROR_LIMIT
                                     : QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                                 status == QW_STATUS_ERR_RESOURCE_LIMIT
                                     ? "too many /ActualText spans for one page"
                                     : "cannot copy structure /ActualText span");
                }
                return status;
            }
            result->element_actual_span[index] = (uint32_t)result->actual_count;
            element->flags |= QW_PDF_ELEMENT_FLAG_HAS_ACTUAL_TEXT;
        }
    }

    /* MCID consistency conflicts. */
    /* Content duplicates and content MCIDs missing from structure. */
    for (index = 0u; index < content_count; ++index) {
        uint32_t mcid = content[index].mcid;
        int in_structure = 0;
        size_t element_index;
        if (mcid == T13_NO_MCID) {
            continue;
        }
        if (content[index].count > 1u) {
            char detail[96];
            snprintf(detail, sizeof(detail),
                     "MCID %u occurs in %u content sequences", (unsigned)mcid,
                     (unsigned)content[index].count);
            status = t13_struct_conflict(
                &ctx, QW_PDF_STRUCT_CONFLICT_MCID_DUPLICATE_CONTENT,
                QW_PDF_STRUCT_CONFLICT_CODE_DUPLICATE_CONTENT, mcid,
                content[index].scope, 0, detail);
            if (status != QW_STATUS_OK) {
                if (error != NULL) {
                    qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                 QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                                 "cannot record duplicate content MCID");
                }
                return status;
            }
        }
        for (element_index = 0u; element_index < result->element_count;
             ++element_index) {
            if (t13_node_has_mcid(&ctx.nodes[selected_order[element_index]],
                                  mcid)) {
                in_structure = 1;
                break;
            }
        }
        if (!in_structure) {
            status = t13_struct_conflict(
                &ctx, QW_PDF_STRUCT_CONFLICT_MCID_WITHOUT_STRUCTURE,
                QW_PDF_STRUCT_CONFLICT_CODE_MCID_WITHOUT_STRUCTURE, mcid,
                content[index].scope, 0,
                "marked-content MCID is not referenced by any structure "
                "element");
            if (status != QW_STATUS_OK) {
                if (error != NULL) {
                    qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                 QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                                 "cannot record untagged MCID");
                }
                return status;
            }
        }
    }

    /* ParentTree entries that point at an element which does not list the
     * MCID in /K are inconsistent, for content MCIDs and structure-only MCIDs
     * alike. */
    for (index = 0u; index < ctx.map_count; ++index) {
        uint32_t mcid = ctx.map[index].mcid;
        uint32_t node = ctx.map[index].node;
        if (!ctx.map[index].from_parent_tree || node == T13_NO_NODE) {
            continue;
        }
        if (!t13_node_has_mcid(&ctx.nodes[node], mcid)) {
            char detail[128];
            int content_index =
                t13_content_mcid_find(content, content_count, mcid);
            snprintf(detail, sizeof(detail),
                     "ParentTree maps MCID %u to an element that does not list "
                     "it in /K",
                     (unsigned)mcid);
            status = t13_struct_conflict(
                &ctx, QW_PDF_STRUCT_CONFLICT_PARENT_MISMATCH,
                QW_PDF_STRUCT_CONFLICT_CODE_PARENT_MISMATCH, mcid,
                content_index >= 0 ? content[content_index].scope : 0u,
                ctx.nodes[node].object_number, detail);
            if (status != QW_STATUS_OK) {
                if (error != NULL) {
                    qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                 QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                                 "cannot record parent mismatch");
                }
                return status;
            }
            if (mcid <= T13_MAX_MCID) {
                result->mcid_parent_mismatch[mcid] = 1u;
            }
        }
    }

    /* Structure duplicates, missing content, ActualText conflicts. */
    {
        uint32_t *seen = (uint32_t *)qw_arena_zalloc(
            arena, ((size_t)T13_MAX_MCID + 1u) * sizeof(*seen), 8u);
        if (seen == NULL) {
            if (error != NULL) {
                qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                             QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                             "cannot allocate MCID index");
            }
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        for (index = 0u; index < result->element_count; ++index) {
            QwPdfStructElement *element = &result->elements[index];
            for (size_t child = 0u; child < element->mcid_count; ++child) {
                uint32_t mcid =
                    result->element_mcids[element->mcid_offset + child];
                if (mcid > T13_MAX_MCID) {
                    continue;
                }
                if (seen[mcid] == 0u) {
                    seen[mcid] = element->ordinal;
                } else {
                    char detail[96];
                    snprintf(detail, sizeof(detail),
                             "MCID %u is referenced by more than one structure "
                             "element",
                             (unsigned)mcid);
                    status = t13_struct_conflict(
                        &ctx,
                        QW_PDF_STRUCT_CONFLICT_MCID_DUPLICATE_STRUCT,
                        QW_PDF_STRUCT_CONFLICT_CODE_DUPLICATE_STRUCT, mcid, 0u,
                        element->object_number, detail);
                    if (status != QW_STATUS_OK) {
                        if (error != NULL) {
                            qw_error_set(
                                error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                                "cannot record duplicate structure MCID");
                        }
                        return status;
                    }
                }
                if (t13_content_mcid_find(content, content_count, mcid) < 0) {
                    char detail[96];
                    snprintf(detail, sizeof(detail),
                             "structure MCID %u does not occur in the page "
                             "content",
                             (unsigned)mcid);
                    status = t13_struct_conflict(
                        &ctx,
                        QW_PDF_STRUCT_CONFLICT_MCID_MISSING_IN_CONTENT,
                        QW_PDF_STRUCT_CONFLICT_CODE_MISSING_IN_CONTENT, mcid,
                        0u, element->object_number, detail);
                    if (status != QW_STATUS_OK) {
                        if (error != NULL) {
                            qw_error_set(
                                error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                                "cannot record missing MCID");
                        }
                        return status;
                    }
                }
            }
        }
    }

    /* Compare marked-content ActualText with structure ActualText for the same
     * MCID. */
    for (index = 0u; index < result->element_count; ++index) {
        QwPdfStructElement *element = &result->elements[index];
        size_t child;
        for (child = 0u; child < element->mcid_count; ++child) {
            uint32_t mcid =
                result->element_mcids[element->mcid_offset + child];
            size_t actual_index;
            const QwPdfActualTextSpan *marked = NULL;
            for (actual_index = 0u; actual_index < result->actual_count;
                 ++actual_index) {
                const QwPdfActualTextSpan *span = &result->actual[actual_index];
                if ((span->source_flags & QW_PDF_ACTUAL_TEXT_FLAG_MARKED_CONTENT) &&
                    span->mcid == mcid) {
                    marked = span;
                    break;
                }
            }
            if (marked != NULL && element->actual_text != NULL &&
                strcmp(marked->text, element->actual_text) != 0) {
                char detail[160];
                snprintf(detail, sizeof(detail),
                         "MCID %u: marked-content /ActualText differs from "
                         "the structure element's /ActualText",
                         (unsigned)mcid);
                status = t13_struct_conflict(
                    &ctx, QW_PDF_STRUCT_CONFLICT_ACTUALTEXT_CONFLICT,
                    QW_PDF_STRUCT_CONFLICT_CODE_ACTUALTEXT_CONFLICT, mcid, 0u,
                    element->object_number, detail);
                if (status != QW_STATUS_OK) {
                    if (error != NULL) {
                        qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                     QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                                     "cannot record ActualText conflict");
                    }
                    return status;
                }
            }
        }
    }
    (void)parent_tree_found;
    (void)struct_parents;
    return QW_STATUS_OK;
}
