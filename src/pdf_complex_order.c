/*
 * T10 run segmentation, bidirectional reorder and Indic pre-base reorder.
 *
 * Input clusters are in paint order (the document's own glyph order).  T10
 * never changes paint order: it only assigns a reading (logical) order and a
 * direction to each cluster.
 *
 * Bidirectional reorder is a UAX #9 subset applied to a painted line run:
 * the base direction is taken from the first strong cluster in paint order
 * (the run is treated as one paragraph), W7/N1/N2/I1/I2 of UAX #9 resolve
 * levels on the painted sequence and L2 reverses it into reading order.
 * Since L2 is an involution, applying it to the painted (visual) sequence is
 * the inverse of the display reorder.  Numbers (EN/AN) keep their own LTR
 * order at even level; RTL clusters get an odd level.  N0 bracket pairs are
 * resolved with the Unicode paired-bracket data when the Unicode package is
 * enabled. Explicit embedding and isolate controls, L1 trailing whitespace
 * and mirroring are not implemented (no glyph is reshaped or mirrored by
 * T10).
 *
 * Indic reorder covers the single pre-base vowel sign painted directly
 * before its base consonant: the sign is moved after that consonant in
 * reading order.  Reph, conjuncts, nukta and two-part vowels are reported as
 * unresolved and left in paint order.
 */

#include "pdf_complex_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static double complex_hypot(double x, double y) {
    return sqrt(x * x + y * y);
}

/* Bidi class of one cluster: first strong scalar, else digits, else WS/ON. */
static uint8_t complex_cluster_class(const QwComplexOrderCluster *cluster,
                                     int *has_indic, int *has_rtl) {
    uint32_t index;
    int saw_en = 0;
    int saw_an = 0;
    int all_ws = cluster->scalar_count > 0u ? 1 : 0;
    for (index = 0u; index < cluster->scalar_count; ++index) {
        uint32_t cp = cluster->scalars[index];
        int cls = qw_pdf_complex_bidi_class(cp);
        if (qw_pdf_complex_is_indic(cp)) {
            *has_indic = 1;
        }
        if (cls == QW_COMPLEX_BIDI_R) {
            *has_rtl = 1;
            return QW_COMPLEX_BIDI_R;
        }
        if (cls == QW_COMPLEX_BIDI_L) {
            return QW_COMPLEX_BIDI_L;
        }
        if (cls == QW_COMPLEX_BIDI_EN) {
            saw_en = 1;
        } else if (cls == QW_COMPLEX_BIDI_AN) {
            saw_an = 1;
        }
        if (cls != QW_COMPLEX_BIDI_WS) {
            all_ws = 0;
        }
    }
    if (saw_en) {
        return QW_COMPLEX_BIDI_EN;
    }
    if (saw_an) {
        return QW_COMPLEX_BIDI_AN;
    }
    if (cluster->is_whitespace || all_ws) {
        return QW_COMPLEX_BIDI_WS;
    }
    return QW_COMPLEX_BIDI_ON;
}

/* UAX #9 subset: levels (I1/I2) and L2 reversal on the painted sequence. */
static void complex_bidi_resolve(const QwComplexOrderCluster *clusters,
                                 const uint8_t *classes, size_t count,
                                 uint8_t *levels, uint32_t *logical) {
    int base = 0; /* 0 = LTR, 1 = RTL */
    size_t index;
    int prev_strong = 0; /* 0 none, 1 L, 2 R */
    uint8_t *types = (uint8_t *)malloc(count * sizeof(uint8_t));
    size_t *opens = (size_t *)malloc(count * sizeof(size_t));
    if (types == NULL) {
        /* Cannot allocate the work array; fall back to paint order, LTR. */
        for (index = 0u; index < count; ++index) {
            levels[index] = 0u;
            logical[index] = (uint32_t)index;
        }
        return;
    }
    if (opens == NULL) {
        free(types);
        for (index = 0u; index < count; ++index) {
            levels[index] = 0u;
            logical[index] = (uint32_t)index;
        }
        return;
    }
    memcpy(types, classes, count * sizeof(uint8_t));
    for (index = 0u; index < count; ++index) {
        if (classes[index] == QW_COMPLEX_BIDI_L) {
            base = 0;
            break;
        }
        if (classes[index] == QW_COMPLEX_BIDI_R) {
            base = 1;
            break;
        }
    }
    /* W7: EN becomes L when the previous strong type is L. */
    for (index = 0u; index < count; ++index) {
        if (types[index] == QW_COMPLEX_BIDI_L) {
            prev_strong = 1;
        } else if (types[index] == QW_COMPLEX_BIDI_R) {
            prev_strong = 2;
        } else if (types[index] == QW_COMPLEX_BIDI_EN &&
                   prev_strong == 1) {
            types[index] = QW_COMPLEX_BIDI_L;
        }
    }
    /* N0 (bracketed strong-type resolution), using the paired-bracket data
     * when the Unicode package is available. Pairs are handled as they close
     * (innermost first); outer pairs see the types resolved for inner pairs. */
    {
        size_t open_count = 0u;
        for (index = 0u; index < count; ++index) {
            uint32_t paired = 0u;
            int kind = 0;
            if (clusters[index].scalar_count != 1u ||
                clusters[index].scalars == NULL) {
                continue;
            }
            kind = qw_pdf_complex_bidi_bracket(clusters[index].scalars[0],
                                               &paired);
            if (kind == 1) {
                opens[open_count++] = index;
            } else if (kind == 2) {
                size_t cursor = open_count;
                while (cursor > 0u) {
                    cursor--;
                    if (clusters[opens[cursor]].scalar_count == 1u &&
                        clusters[opens[cursor]].scalars != NULL &&
                        clusters[opens[cursor]].scalars[0] == paired) {
                        size_t open_index = opens[cursor];
                        size_t scan;
                        int has_embedded = 0;
                        int has_opposite = 0;
                        int embedded = base != 0 ? 2 : 1;
                        int opposite = embedded == 2 ? 1 : 2;
                        for (scan = open_index + 1u; scan < index; scan++) {
                            uint8_t type = types[scan];
                            int strong = 0;
                            if (type == QW_COMPLEX_BIDI_L) {
                                strong = 1;
                            } else if (type == QW_COMPLEX_BIDI_R ||
                                       type == QW_COMPLEX_BIDI_EN ||
                                       type == QW_COMPLEX_BIDI_AN) {
                                strong = 2;
                            }
                            if (strong == embedded) {
                                has_embedded = 1;
                                break;
                            } else if (strong != 0) {
                                has_opposite = 1;
                            }
                        }
                        open_count = cursor;
                        if (has_embedded) {
                            types[open_index] =
                                (uint8_t)(embedded == 1 ? QW_COMPLEX_BIDI_L
                                                        : QW_COMPLEX_BIDI_R);
                            types[index] = types[open_index];
                        } else if (has_opposite) {
                            int previous = 0;
                            int following = 0;
                            for (scan = open_index; scan > 0u; scan--) {
                                uint8_t type = types[scan - 1u];
                                if (type == QW_COMPLEX_BIDI_L) {
                                    previous = 1;
                                    break;
                                }
                                if (type == QW_COMPLEX_BIDI_R ||
                                    type == QW_COMPLEX_BIDI_EN ||
                                    type == QW_COMPLEX_BIDI_AN) {
                                    previous = 2;
                                    break;
                                }
                            }
                            if (previous == 0) previous = embedded;
                            if (previous != embedded) {
                                types[open_index] =
                                    (uint8_t)(opposite == 1
                                                  ? QW_COMPLEX_BIDI_L
                                                  : QW_COMPLEX_BIDI_R);
                                types[index] = types[open_index];
                            } else {
                                for (scan = index + 1u; scan < count; scan++) {
                                    uint8_t type = types[scan];
                                    if (type == QW_COMPLEX_BIDI_L) {
                                        following = 1;
                                        break;
                                    }
                                    if (type == QW_COMPLEX_BIDI_R ||
                                        type == QW_COMPLEX_BIDI_EN ||
                                        type == QW_COMPLEX_BIDI_AN) {
                                        following = 2;
                                        break;
                                    }
                                }
                                if (following == 0) following = embedded;
                                types[open_index] =
                                    (uint8_t)(following != embedded
                                                  ? (opposite == 1
                                                         ? QW_COMPLEX_BIDI_L
                                                         : QW_COMPLEX_BIDI_R)
                                                  : (embedded == 1
                                                         ? QW_COMPLEX_BIDI_L
                                                         : QW_COMPLEX_BIDI_R));
                                types[index] = types[open_index];
                            }
                        }
                        break;
                    }
                }
            }
        }
    }
    /* N1/N2: neutrals take the surrounding strong type (EN/AN count as R)
     * or the paragraph direction at the edges. */
    for (index = 0u; index < count; ++index) {
        int prev;
        int next;
        int resolved;
        if (types[index] != QW_COMPLEX_BIDI_WS &&
            types[index] != QW_COMPLEX_BIDI_ON) {
            continue;
        }
        prev = base != 0 ? 2 : 1;
        {
            size_t back = index;
            while (back > 0u) {
                uint8_t t = types[back - 1u];
                back--;
                if (t == QW_COMPLEX_BIDI_L) {
                    prev = 1;
                    break;
                }
                if (t == QW_COMPLEX_BIDI_R || t == QW_COMPLEX_BIDI_EN ||
                    t == QW_COMPLEX_BIDI_AN) {
                    prev = 2;
                    break;
                }
            }
        }
        next = base != 0 ? 2 : 1;
        {
            size_t fwd = index + 1u;
            while (fwd < count) {
                uint8_t t = types[fwd];
                fwd++;
                if (t == QW_COMPLEX_BIDI_L) {
                    next = 1;
                    break;
                }
                if (t == QW_COMPLEX_BIDI_R || t == QW_COMPLEX_BIDI_EN ||
                    t == QW_COMPLEX_BIDI_AN) {
                    next = 2;
                    break;
                }
            }
        }
        resolved = prev == next ? prev : (base != 0 ? 2 : 1);
        types[index] = resolved == 1 ? QW_COMPLEX_BIDI_L : QW_COMPLEX_BIDI_R;
    }
    /* I1 (even base) / I2 (odd base). */
    for (index = 0u; index < count; ++index) {
        uint8_t t = types[index];
        if (base == 0) {
            if (t == QW_COMPLEX_BIDI_R) {
                levels[index] = 1u;
            } else if (t == QW_COMPLEX_BIDI_EN || t == QW_COMPLEX_BIDI_AN) {
                levels[index] = 2u;
            } else {
                levels[index] = 0u;
            }
        } else {
            if (t == QW_COMPLEX_BIDI_L || t == QW_COMPLEX_BIDI_EN ||
                t == QW_COMPLEX_BIDI_AN) {
                levels[index] = 2u;
            } else {
                levels[index] = 1u;
            }
        }
    }
    free(opens);
    free(types);
    /* L2: reverse contiguous runs at each level from the highest down to 1.
     * The painted sequence is the display order; applying L2 to it yields
     * the reading order (L2 is an involution). */
    for (index = 0u; index < count; ++index) {
        logical[index] = (uint32_t)index;
    }
    {
        uint8_t highest = 0u;
        for (index = 0u; index < count; ++index) {
            if (levels[index] > highest) {
                highest = levels[index];
            }
        }
        if (highest > 0u) {
            int level = (int)highest;
            for (; level >= 1; --level) {
                size_t pos = 0u;
                while (pos < count) {
                    size_t end;
                    if ((int)levels[logical[pos]] < level) {
                        pos++;
                        continue;
                    }
                    end = pos + 1u;
                    while (end < count &&
                           (int)levels[logical[end]] >= level) {
                        end++;
                    }
                    {
                        size_t lo = pos;
                        size_t hi = end;
                        while (lo + 1u < hi) {
                            uint32_t tmp = logical[lo];
                            logical[lo] = logical[hi - 1u];
                            logical[hi - 1u] = tmp;
                            lo++;
                            hi--;
                        }
                    }
                    pos = end;
                }
            }
        }
    }
}

static int complex_cluster_is_prebase_matra(
    const QwComplexOrderCluster *cluster) {
    uint32_t index;
    int saw_matra = 0;
    for (index = 0u; index < cluster->scalar_count; ++index) {
        uint32_t cp = cluster->scalars[index];
        if (qw_pdf_complex_is_prebase_matra(cp)) {
            saw_matra = 1;
        } else if (!qw_pdf_complex_is_combining(cp)) {
            return 0;
        }
    }
    return saw_matra;
}

static int complex_cluster_has_indic_base(
    const QwComplexOrderCluster *cluster) {
    uint32_t index;
    for (index = 0u; index < cluster->scalar_count; ++index) {
        if (qw_pdf_complex_is_indic_base(cluster->scalars[index])) {
            return 1;
        }
    }
    return 0;
}

/* Indicator for whether a run needs the Indic pre-base reorder; returns the
 * number of unresolved pre-base signs left in place. */
static void complex_indic_reorder(const QwComplexOrderCluster *clusters,
                                  size_t count, uint32_t *logical,
                                  size_t run_offset, QwReport *report) {
    size_t index;
    for (index = 0u; index < count; ++index) {
        logical[index] = (uint32_t)index;
    }
    for (index = 0u; index < count; ++index) {
        size_t pos;
        if (!complex_cluster_is_prebase_matra(&clusters[index])) {
            continue;
        }
        /* Locate this pre-base sign in the current order and move it after
         * the next base consonant in the same run. */
        pos = index;
        {
            size_t at;
            for (at = 0u; at < count; ++at) {
                if (logical[at] == (uint32_t)index) {
                    pos = at;
                    break;
                }
            }
        }
        if (pos + 1u < count &&
            complex_cluster_has_indic_base(&clusters[logical[pos + 1u]])) {
            uint32_t tmp = logical[pos];
            logical[pos] = logical[pos + 1u];
            logical[pos + 1u] = tmp;
        } else if (report != NULL) {
            char detail[160];
            uint32_t scalar = 0u;
            uint32_t k;
            for (k = 0u; k < clusters[index].scalar_count; ++k) {
                if (qw_pdf_complex_is_prebase_matra(
                        clusters[index].scalars[k])) {
                    scalar = clusters[index].scalars[k];
                    break;
                }
            }
            snprintf(detail, sizeof(detail),
                     "cluster %u U+%04X: pre-base sign is not directly "
                     "before a base consonant in the run",
                     (unsigned)(run_offset + index), (unsigned)scalar);
            qw_report_add_warning(
                report, QW_PDF_COMPLEX_WARN_REORDER_UNRESOLVED,
                "Indic pre-base vowel sign could not be reordered; the "
                "painted order is kept",
                detail);
        }
    }
}

int qw_pdf_complex_order_runs(QwArena *arena, QwReport *report,
                              const QwComplexOrderCluster *clusters,
                              size_t count, uint32_t *out_logical,
                              QwPdfLayoutDirection *out_direction,
                              uint8_t *out_rtl_flag, QwError *error) {
    uint8_t *classes;
    uint8_t *levels;
    uint32_t *logical_local;
    size_t run_start;
    size_t index;
    (void)arena;
    (void)error;
    if (count == 0u) {
        return 1;
    }
    classes = (uint8_t *)malloc(count * sizeof(uint8_t));
    levels = (uint8_t *)malloc(count * sizeof(uint8_t));
    logical_local = (uint32_t *)malloc(count * sizeof(uint32_t));
    if (classes == NULL || levels == NULL || logical_local == NULL) {
        free(classes);
        free(levels);
        free(logical_local);
        return 0;
    }
    for (index = 0u; index < count; ++index) {
        out_logical[index] = (uint32_t)index;
        out_direction[index] = QW_PDF_LAYOUT_DIRECTION_LTR;
        out_rtl_flag[index] = 0u;
        levels[index] = 0u;
    }
    run_start = 0u;
    for (index = 1u; index <= count; ++index) {
        int split = index == count;
        if (!split) {
            const QwComplexOrderCluster *prev = &clusters[index - 1u];
            const QwComplexOrderCluster *cur = &clusters[index];
            double h_prev = complex_hypot(prev->up.dx, prev->up.dy);
            double h_cur = complex_hypot(cur->up.dx, cur->up.dy);
            double height = h_prev > h_cur ? h_prev : h_cur;
            double dot = prev->baseline.dx * cur->baseline.dx +
                         prev->baseline.dy * cur->baseline.dy;
            double perp_x;
            double perp_y;
            double dy;
            double gap;
            if (height < 1e-6) {
                height = 1.0;
            }
            if (dot < 0.999) {
                split = 1;
            } else {
                perp_x = -prev->baseline.dy;
                perp_y = prev->baseline.dx;
                dy = (cur->origin.x - prev->origin.x) * perp_x +
                     (cur->origin.y - prev->origin.y) * perp_y;
                gap = (cur->origin.x - (prev->origin.x + prev->advance.dx)) *
                          prev->baseline.dx +
                      (cur->origin.y - (prev->origin.y + prev->advance.dy)) *
                          prev->baseline.dy;
                if (fabs(dy) > 0.5 * height || gap > 3.0 * height ||
                    gap < -3.0 * height) {
                    split = 1;
                }
            }
        }
        if (!split) {
            continue;
        }
        {
            size_t run_count = index - run_start;
            int has_indic = 0;
            int has_rtl = 0;
            size_t k;
            for (k = 0u; k < run_count; ++k) {
                classes[run_start + k] = complex_cluster_class(
                    &clusters[run_start + k], &has_indic, &has_rtl);
            }
            if (has_rtl && has_indic && report != NULL) {
                char detail[160];
                snprintf(detail, sizeof(detail), "run at cluster %u",
                         (unsigned)run_start);
                qw_report_add_warning(
                    report, QW_PDF_COMPLEX_WARN_MIXED_REORDER,
                    "run mixes RTL and Indic clusters; only the bidi reorder "
                    "is applied and Indic signs keep the painted order",
                    detail);
                has_indic = 0;
            }
            if (has_rtl) {
                complex_bidi_resolve(&clusters[run_start],
                                     &classes[run_start], run_count,
                                     &levels[run_start],
                                     &logical_local[run_start]);
                for (k = 0u; k < run_count; ++k) {
                    uint8_t lev = levels[run_start + k];
                    uint8_t rtl = (uint8_t)(lev & 1u);
                    out_direction[run_start + k] =
                        rtl ? QW_PDF_LAYOUT_DIRECTION_RTL
                            : QW_PDF_LAYOUT_DIRECTION_LTR;
                    out_rtl_flag[run_start + k] = rtl;
                }
            } else if (has_indic) {
                complex_indic_reorder(&clusters[run_start], run_count,
                                      &logical_local[run_start], run_start,
                                      report);
                for (k = 0u; k < run_count; ++k) {
                    out_direction[run_start + k] = QW_PDF_LAYOUT_DIRECTION_LTR;
                    out_rtl_flag[run_start + k] = 0u;
                }
            } else {
                for (k = 0u; k < run_count; ++k) {
                    logical_local[run_start + k] = (uint32_t)k;
                    out_direction[run_start + k] = QW_PDF_LAYOUT_DIRECTION_LTR;
                    out_rtl_flag[run_start + k] = 0u;
                }
            }
            for (k = 0u; k < run_count; ++k) {
                out_logical[run_start + k] =
                    (uint32_t)run_start + logical_local[run_start + k];
            }
        }
        run_start = index;
    }
    free(classes);
    free(levels);
    free(logical_local);
    return 1;
}
