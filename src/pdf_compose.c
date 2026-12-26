/*
 * Object-level PDF composition: merge and split (v0.8).
 *
 * The composer copies page dictionaries, content streams, resources,
 * annotations and the objects reachable from them into a new file. It never
 * re-lays-out or re-encodes content: text, fonts, images and vector operators
 * survive byte for byte inside each page, which is what a merge or a page
 * split is expected to preserve.
 *
 * Output is deterministic: page objects come first in page order, referenced
 * objects follow in discovery order, and no timestamp, random value or file id
 * is written. Streams keep their original filter chain and raw bytes. Merge
 * and split retain the first source's root /Outlines only when all of its
 * pages are selected, remapping page destinations through the page map, and
 * retain a /Dests dictionary or /Names /Dests destination tree (indirect or
 * inline) with those outlines; form fields and tagged structure are still
 * dropped.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/internal/pdf_internal.h"

/* ------------------------------------------------------------- helpers --- */

static int qw_pdfc_puts(QwBuffer *out, const char *text) {
    return qw_buffer_append_cstr(out, text);
}

static int qw_pdfc_printf(QwBuffer *out, const char *format, ...) {
    char stack[256];
    va_list args;
    int written;
    va_start(args, format);
    written = vsnprintf(stack, sizeof(stack), format, args);
    va_end(args);
    if (written < 0) {
        return QW_STATUS_ERR_INTERNAL;
    }
    if ((size_t)written < sizeof(stack)) {
        return qw_buffer_append(out, stack, (size_t)written);
    }
    {
        char *heap = (char *)malloc((size_t)written + 1u);
        int status;
        if (heap == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        va_start(args, format);
        vsnprintf(heap, (size_t)written + 1u, format, args);
        va_end(args);
        status = qw_buffer_append(out, heap, (size_t)written);
        free(heap);
        return status;
    }
}

/* Deterministic real formatting: six decimals, trailing zeros trimmed. */
static void qw_pdfc_real(char *buffer, size_t capacity, double value) {
    size_t length;
    if (value == (double)(long long)value && value > -1e15 && value < 1e15) {
        snprintf(buffer, capacity, "%lld", (long long)value);
        return;
    }
    snprintf(buffer, capacity, "%.6f", value);
    length = strlen(buffer);
    while (length > 1u && buffer[length - 1u] == '0') {
        buffer[--length] = '\0';
    }
    if (length > 1u && buffer[length - 1u] == '.') {
        buffer[--length] = '\0';
    }
}

static int qw_pdfc_put_real(QwBuffer *out, double value) {
    char text[64];
    qw_pdfc_real(text, sizeof(text), value);
    return qw_pdfc_puts(out, text);
}

static int qw_pdfc_put_string(QwBuffer *out, const uint8_t *data, size_t size) {
    size_t i;
    int status = qw_buffer_append_byte(out, '(');
    if (status != QW_STATUS_OK) {
        return status;
    }
    for (i = 0; i < size; i++) {
        uint8_t byte = data[i];
        if (byte == '(' || byte == ')' || byte == '\\') {
            status = qw_buffer_append_byte(out, '\\');
            if (status == QW_STATUS_OK) {
                status = qw_buffer_append_byte(out, byte);
            }
        } else if (byte >= 0x20u && byte <= 0x7eu) {
            status = qw_buffer_append_byte(out, byte);
        } else {
            status = qw_pdfc_printf(out, "\\%03o", (unsigned)byte);
        }
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    return qw_buffer_append_byte(out, ')');
}

static int qw_pdfc_put_name(QwBuffer *out, const char *name) {
    const unsigned char *p = (const unsigned char *)name;
    int status = qw_buffer_append_byte(out, '/');
    if (status != QW_STATUS_OK) {
        return status;
    }
    for (; p != NULL && *p != '\0'; p++) {
        unsigned char byte = *p;
        int regular = byte > 0x20u && byte < 0x7fu;
        if (byte == '#' || byte == '(' || byte == ')' || byte == '<' ||
            byte == '>' || byte == '[' || byte == ']' || byte == '{' ||
            byte == '}' || byte == '/' || byte == '%') {
            regular = 0;
        }
        if (regular) {
            status = qw_buffer_append_byte(out, byte);
        } else {
            status = qw_pdfc_printf(out, "#%02X", (unsigned)byte);
        }
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    return status;
}

/* ---------------------------------------------------------- object maps --- */

typedef struct QwPdfcEntry {
    size_t doc;
    long long number;
    size_t value;
    int used;
} QwPdfcEntry;

typedef struct QwPdfcMap {
    QwPdfcEntry *slots;
    size_t capacity;
    size_t used;
} QwPdfcMap;

static unsigned long long qw_pdfc_hash(size_t doc, long long number) {
    unsigned long long hash = 1469598103934665603ull;
    unsigned long long value = (unsigned long long)number;
    size_t i;
    hash = (hash ^ (unsigned long long)doc) * 1099511628211ull;
    for (i = 0; i < sizeof(value); i++) {
        hash = (hash ^ ((value >> (i * 8u)) & 0xffu)) * 1099511628211ull;
    }
    return hash;
}

static int qw_pdfc_map_resize(QwPdfcMap *map, size_t capacity) {
    QwPdfcEntry *slots;
    size_t i;
    if (capacity < 16u) {
        capacity = 16u;
    }
    slots = (QwPdfcEntry *)calloc(capacity, sizeof(QwPdfcEntry));
    if (slots == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (i = 0; i < map->capacity; i++) {
        QwPdfcEntry *entry = &map->slots[i];
        size_t slot;
        if (!entry->used) {
            continue;
        }
        slot = (size_t)(qw_pdfc_hash(entry->doc, entry->number) &
                        (unsigned long long)(capacity - 1u));
        while (slots[slot].used) {
            slot = (slot + 1u) & (capacity - 1u);
        }
        slots[slot] = *entry;
    }
    free(map->slots);
    map->slots = slots;
    map->capacity = capacity;
    return QW_STATUS_OK;
}

static int qw_pdfc_map_put(QwPdfcMap *map, size_t doc, long long number,
                           size_t value) {
    size_t slot;
    if (map->capacity == 0u ||
        (map->used + 1u) * 4u >= map->capacity * 3u) {
        size_t capacity = map->capacity == 0u ? 64u : map->capacity * 2u;
        int status = qw_pdfc_map_resize(map, capacity);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    slot = (size_t)(qw_pdfc_hash(doc, number) &
                    (unsigned long long)(map->capacity - 1u));
    while (map->slots[slot].used) {
        if (map->slots[slot].doc == doc &&
            map->slots[slot].number == number) {
            map->slots[slot].value = value;
            return QW_STATUS_OK;
        }
        slot = (slot + 1u) & (map->capacity - 1u);
    }
    map->slots[slot].doc = doc;
    map->slots[slot].number = number;
    map->slots[slot].value = value;
    map->slots[slot].used = 1;
    map->used++;
    return QW_STATUS_OK;
}

/* Returns 1 when found (value written), 0 otherwise. */
static int qw_pdfc_map_get(const QwPdfcMap *map, size_t doc, long long number,
                           size_t *value) {
    size_t slot;
    if (map->capacity == 0u) {
        return 0;
    }
    slot = (size_t)(qw_pdfc_hash(doc, number) &
                    (unsigned long long)(map->capacity - 1u));
    while (map->slots[slot].used) {
        if (map->slots[slot].doc == doc &&
            map->slots[slot].number == number) {
            if (value != NULL) {
                *value = map->slots[slot].value;
            }
            return 1;
        }
        slot = (slot + 1u) & (map->capacity - 1u);
    }
    return 0;
}

static void qw_pdfc_map_free(QwPdfcMap *map) {
    free(map->slots);
    memset(map, 0, sizeof(*map));
}

/* ---------------------------------------------------------------- state --- */

typedef struct QwPdfcPageRef {
    size_t doc;
    size_t page;
    size_t number; /* destination object number */
} QwPdfcPageRef;

typedef struct QwPdfcState {
    QwArena *arena;
    QwPdfDocument **docs;
    size_t doc_count;
    QwPdfcPageRef *pages;
    size_t page_count;
    QwPdfcMap page_numbers;   /* (doc, source page object) -> destination */
    QwPdfcMap object_numbers; /* (doc, source object) -> destination */
    QwBuffer *bodies;         /* index = destination number, 0 unused */
    QwPdfDocument **object_doc;
    QwPdfObj **object_ptr;
    size_t object_capacity;
    size_t object_count;
    size_t pages_tree;
    size_t catalog;
    size_t info_number;
    size_t outline_number;
    size_t outline_dests_number;
    QwPdfObj *outline_dests_object;
    int outline_dests_in_names;
    QwReport *report;
    int warned_structure;
    int borrow_docs; /* serializer over an existing document: do not close docs */
} QwPdfcState;

static int qw_pdfc_reserve(QwPdfcState *state, size_t capacity) {
    if (capacity <= state->object_capacity) {
        return QW_STATUS_OK;
    }
    {
        size_t grown_capacity = state->object_capacity == 0u
                                    ? 64u
                                    : state->object_capacity;
        QwBuffer *bodies;
        QwPdfDocument **docs;
        QwPdfObj **objects;
        size_t i;
        while (grown_capacity < capacity) {
            grown_capacity *= 2u;
        }
        bodies = (QwBuffer *)realloc(state->bodies,
                                     grown_capacity * sizeof(QwBuffer));
        if (bodies == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        state->bodies = bodies;
        docs = (QwPdfDocument **)realloc(state->object_doc,
                                         grown_capacity *
                                             sizeof(QwPdfDocument *));
        if (docs == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        state->object_doc = docs;
        objects = (QwPdfObj **)realloc(state->object_ptr,
                                       grown_capacity * sizeof(QwPdfObj *));
        if (objects == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        state->object_ptr = objects;
        for (i = state->object_capacity; i < grown_capacity; i++) {
            memset(&bodies[i], 0, sizeof(bodies[i]));
            docs[i] = NULL;
            objects[i] = NULL;
        }
        state->object_capacity = grown_capacity;
    }
    return QW_STATUS_OK;
}

static int qw_pdfc_include_structure(QwPdfcState *state) {
    QwPdfDocument *first = state->doc_count > 0u ? state->docs[0] : NULL;
    int dropped_outline = 0;
    if (first != NULL && first->root != NULL &&
        state->outline_number == 0u &&
        qw_pdf_dict_get(first, first->root, "Outlines") != NULL) {
        dropped_outline = 1;
    }
    if (state->report == NULL || state->warned_structure) {
        return QW_STATUS_OK;
    }
    if (!dropped_outline && first != NULL && first->root != NULL &&
        qw_pdf_dict_get(first, first->root, "AcroForm") == NULL &&
        qw_pdf_dict_get(first, first->root, "StructTreeRoot") == NULL) {
        return QW_STATUS_OK;
    }
    state->warned_structure = 1;
    return qw_report_add_warning(
        state->report, "pdf/compose_structure_dropped",
        "form fields, tagged structure and outlines not retained by this "
        "composition are not copied; page content and reachable page-level "
        "objects are preserved",
        NULL);
}

static QwPdfDocument *qw_pdfc_doc(const QwPdfcState *state, size_t index) {
    return index < state->doc_count ? state->docs[index] : NULL;
}

static int qw_pdfc_page_number(const QwPdfcState *state, size_t doc,
                               long long source_number, size_t *out) {
    return qw_pdfc_map_get(&state->page_numbers, doc, source_number, out);
}

static int qw_pdfc_is_page(QwPdfcState *state, size_t doc_index,
                           QwPdfObj *object) {
    QwPdfDocument *document = qw_pdfc_doc(state, doc_index);
    const char *type;
    if (document == NULL || object == NULL || object->kind != QW_PDF_DICT) {
        return 0;
    }
    type = qw_pdf_obj_name(
        document, qw_pdf_dict_get(document, object, "Type"));
    return type != NULL && strcmp(type, "Page") == 0;
}

/* Assigns a destination number for an indirect object (idempotent). */
static int qw_pdfc_ensure(QwPdfcState *state, size_t doc_index,
                          QwPdfObj *object, size_t *out_number) {
    long long number;
    size_t existing;
    size_t assigned;
    int status;
    if (out_number != NULL) {
        *out_number = 0;
    }
    if (object == NULL || object->kind == QW_PDF_NULL) {
        return QW_STATUS_OK;
    }
    number = object->object_number;
    if (number <= 0) {
        return QW_STATUS_ERR_INTERNAL; /* refs always point at indirect objects */
    }
    if (qw_pdfc_map_get(&state->object_numbers, doc_index, number, &existing)) {
        if (out_number != NULL) {
            *out_number = existing;
        }
        return QW_STATUS_OK;
    }
    assigned = state->object_count + 1u;
    status = qw_pdfc_reserve(state, assigned + 1u);
    if (status != QW_STATUS_OK) {
        return status;
    }
    state->object_count = assigned;
    state->object_doc[assigned] = qw_pdfc_doc(state, doc_index);
    state->object_ptr[assigned] = object;
    qw_buffer_init(&state->bodies[assigned]);
    status = qw_pdfc_map_put(&state->object_numbers, doc_index, number,
                             assigned);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (out_number != NULL) {
        *out_number = assigned;
    }
    return QW_STATUS_OK;
}

static int qw_pdfc_copy_outlines(QwPdfcState *state) {
    QwPdfDocument *first = state->doc_count > 0u ? state->docs[0] : NULL;
    QwPdfObj *outlines;
    size_t i, pages;
    int status;
    if (state->borrow_docs) return QW_STATUS_OK;
    if (first == NULL || first->root == NULL) return QW_STATUS_OK;
    outlines = qw_pdf_dict_get(first, first->root, "Outlines");
    while (outlines != NULL && outlines->kind == QW_PDF_REF) {
        QwPdfObj *next = qw_pdf_resolve(first, outlines);
        if (next == outlines) break;
        outlines = next;
    }
    if (outlines == NULL || outlines->kind != QW_PDF_DICT ||
        outlines->object_number <= 0)
        return QW_STATUS_OK;
    pages = qw_pdf_page_count(first);
    if (pages == 0u) return QW_STATUS_OK;
    for (i = 0u; i < pages; i++) {
        const QwPdfPage *page = qw_pdf_page(first, i);
        size_t destination = 0u;
        if (page == NULL || page->dict == NULL ||
            page->dict->object_number <= 0 ||
            !qw_pdfc_page_number(state, 0u, page->dict->object_number,
                                 &destination) ||
            destination == 0u) {
            return QW_STATUS_OK;
        }
    }
    status = qw_pdfc_ensure(state, 0u, outlines, &state->outline_number);
    if (status != QW_STATUS_OK) return status;
    {
        QwPdfObj *dests = qw_pdf_dict_get(first, first->root, "Dests");
        if (dests != NULL && dests->kind == QW_PDF_DICT) {
            if (dests->object_number > 0) {
                return qw_pdfc_ensure(state, 0u, dests,
                                      &state->outline_dests_number);
            }
            state->outline_dests_object = dests;
            return QW_STATUS_OK;
        }
        {
            QwPdfObj *names = qw_pdf_dict_get(first, first->root, "Names");
            if (names != NULL && names->kind == QW_PDF_DICT) {
                QwPdfObj *names_dests =
                    qw_pdf_dict_get(first, names, "Dests");
                if (names_dests != NULL &&
                    (names_dests->kind == QW_PDF_DICT ||
                     names_dests->kind == QW_PDF_STREAM)) {
                    state->outline_dests_in_names = 1;
                    if (names_dests->object_number > 0) {
                        return qw_pdfc_ensure(
                            state, 0u, names_dests,
                            &state->outline_dests_number);
                    }
                    if (names_dests->kind == QW_PDF_DICT) {
                        state->outline_dests_object = names_dests;
                        return QW_STATUS_OK;
                    }
                }
            }
        }
    }
    return QW_STATUS_OK;
}

/* ------------------------------------------------------------ serializer --- */

static int qw_pdfc_value(QwPdfcState *state, size_t doc_index, QwPdfObj *object,
                         QwBuffer *out);

/* Serializes an object's own body; indirect objects reached as values are
 * emitted as references by qw_pdfc_value() instead. */
static int qw_pdfc_body(QwPdfcState *state, size_t doc_index, QwPdfObj *object,
                        QwBuffer *out);

static int qw_pdfc_ref(QwPdfcState *state, size_t doc_index, QwPdfObj *ref,
                       QwBuffer *out) {
    QwPdfDocument *document = qw_pdfc_doc(state, doc_index);
    QwPdfObj *target;
    size_t number = 0u;
    if (document == NULL) {
        return QW_STATUS_ERR_INTERNAL;
    }
    target = qw_pdf_resolve(document, ref);
    if (target == NULL || target->kind == QW_PDF_NULL) {
        return qw_pdfc_puts(out, "null");
    }
    if (qw_pdfc_is_page(state, doc_index, target)) {
        if (qw_pdfc_page_number(state, doc_index, target->object_number,
                                &number) &&
            number != 0u) {
            return qw_pdfc_printf(out, "%zu 0 R", number);
        }
        /* A reference to a page that is not part of this composition. */
        return qw_pdfc_puts(out, "null");
    }
    {
        int status = qw_pdfc_ensure(state, doc_index, target, &number);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    if (number == 0u) {
        return qw_pdfc_puts(out, "null");
    }
    return qw_pdfc_printf(out, "%zu 0 R", number);
}

static int qw_pdfc_dict_body(QwPdfcState *state, size_t doc_index,
                             const QwPdfDict *dict, QwBuffer *out,
                             const char *const *skip, size_t skip_count) {
    size_t i;
    int status = qw_pdfc_puts(out, "<<");
    if (status != QW_STATUS_OK) {
        return status;
    }
    for (i = 0; i < dict->count; i++) {
        const char *key = dict->entries[i].key;
        size_t s;
        int skipped = 0;
        for (s = 0; s < skip_count; s++) {
            if (skip[s] != NULL && key != NULL && strcmp(key, skip[s]) == 0) {
                skipped = 1;
                break;
            }
        }
        if (skipped) {
            continue;
        }
        status = qw_pdfc_puts(out, "\n");
        if (status == QW_STATUS_OK) {
            status = qw_pdfc_put_name(out, key);
        }
        if (status == QW_STATUS_OK) {
            status = qw_buffer_append_byte(out, ' ');
        }
        if (status == QW_STATUS_OK) {
            status = qw_pdfc_value(state, doc_index, dict->entries[i].value,
                                   out);
        }
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    return qw_pdfc_puts(out, "\n>>");
}

/* Raw stream bytes without copying: /Length when usable, else scan. A stream
 * created in memory by the editor has stream_offset == 0 and its unfiltered
 * payload in stream_data; original parsed streams always have a nonzero file
 * offset and keep their original raw/filtered bytes. */
static int qw_pdfc_stream_bytes(QwPdfcState *state, QwPdfDocument *document,
                                QwPdfObj *stream, const uint8_t **data,
                                size_t *size) {
    QwPdfObj *length_object =
        qw_pdf_stream_dict_get(document, stream, "Length");
    size_t length = 0u;
    (void)state;
    if (stream->stream_offset == 0u && stream->stream_decoded) {
        *data = stream->stream_data;
        *size = stream->stream_size;
        return QW_STATUS_OK;
    }
    if (length_object != NULL && length_object->kind == QW_PDF_INT &&
        length_object->value.integer >= 0) {
        length = (size_t)length_object->value.integer;
    }
    if (length == 0u || stream->stream_offset + length > document->size) {
        size_t position = stream->stream_offset;
        size_t end = 0u;
        if (position + 8u > document->size) {
            return QW_STATUS_ERR_FORMAT;
        }
        {
            size_t i;
            for (i = position; i + 9u <= document->size; i++) {
                if (memcmp(document->data + i, "endstream", 9u) == 0) {
                    end = i;
                    break;
                }
            }
        }
        if (end == 0u || end < position) {
            return QW_STATUS_ERR_FORMAT;
        }
        length = end - position;
        while (length > 0u &&
               (document->data[position + length - 1u] == '\n' ||
                document->data[position + length - 1u] == '\r')) {
            length--;
        }
    }
    if (length == 0u || stream->stream_offset + length > document->size) {
        return QW_STATUS_ERR_FORMAT;
    }
    *data = document->data + stream->stream_offset;
    *size = length;
    return QW_STATUS_OK;
}

static int qw_pdfc_stream(QwPdfcState *state, size_t doc_index,
                          QwPdfObj *stream, QwBuffer *out) {
    QwPdfDocument *document = qw_pdfc_doc(state, doc_index);
    const uint8_t *data = NULL;
    size_t size = 0u;
    size_t i;
    int status;
    int fresh;
    if (document == NULL) {
        return QW_STATUS_ERR_INTERNAL;
    }
    if (document->crypt.active) {
        return QW_STATUS_ERR_SECURITY;
    }
    fresh = stream->stream_offset == 0u && stream->stream_decoded;
    status = qw_pdfc_stream_bytes(state, document, stream, &data, &size);
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = qw_pdfc_puts(out, "<<");
    for (i = 0; status == QW_STATUS_OK && i < stream->stream_dict.count; i++) {
        const char *key = stream->stream_dict.entries[i].key;
        if (key != NULL && strcmp(key, "Length") == 0) {
            continue;
        }
        if (fresh && key != NULL &&
            (strcmp(key, "Filter") == 0 || strcmp(key, "DecodeParms") == 0)) {
            continue;
        }
        status = qw_pdfc_puts(out, "\n");
        if (status == QW_STATUS_OK) {
            status = qw_pdfc_put_name(out, key);
        }
        if (status == QW_STATUS_OK) {
            status = qw_buffer_append_byte(out, ' ');
        }
        if (status == QW_STATUS_OK) {
            status = qw_pdfc_value(state, doc_index,
                                   stream->stream_dict.entries[i].value, out);
        }
    }
    if (status == QW_STATUS_OK) {
        status = qw_pdfc_printf(out, "\n/Length %zu\n>>\nstream\n", size);
    }
    if (status == QW_STATUS_OK && size > 0u) {
        status = qw_buffer_append(out, data, size);
    }
    if (status == QW_STATUS_OK) {
        status = qw_pdfc_puts(out, "\nendstream");
    }
    return status;
}

static int qw_pdfc_value(QwPdfcState *state, size_t doc_index, QwPdfObj *object,
                         QwBuffer *out) {
    size_t number = 0u;
    int status;
    if (object == NULL) {
        return qw_pdfc_puts(out, "null");
    }
    /*
     * A resolved indirect object reached as a value (page.resources,
     * page.contents, an annotation) must be written as a reference: streams
     * are never allowed to be direct objects, and duplicating dictionaries
     * would break sharing.
     */
    if (object->kind != QW_PDF_REF && object->object_number > 0) {
        if (qw_pdfc_is_page(state, doc_index, object)) {
            if (qw_pdfc_page_number(state, doc_index, object->object_number,
                                    &number) &&
                number != 0u) {
                return qw_pdfc_printf(out, "%zu 0 R", number);
            }
            return qw_pdfc_puts(out, "null");
        }
        status = qw_pdfc_ensure(state, doc_index, object, &number);
        if (status != QW_STATUS_OK) {
            return status;
        }
        return number != 0u ? qw_pdfc_printf(out, "%zu 0 R", number)
                            : qw_pdfc_puts(out, "null");
    }
    return qw_pdfc_body(state, doc_index, object, out);
}

static int qw_pdfc_body(QwPdfcState *state, size_t doc_index, QwPdfObj *object,
                        QwBuffer *out) {
    size_t i;
    int status;
    switch (object->kind) {
    case QW_PDF_NULL:
        return qw_pdfc_puts(out, "null");
    case QW_PDF_BOOL:
        return qw_pdfc_puts(out, object->value.boolean ? "true" : "false");
    case QW_PDF_INT:
        return qw_pdfc_printf(out, "%lld", object->value.integer);
    case QW_PDF_REAL:
        return qw_pdfc_put_real(out, object->value.real);
    case QW_PDF_STRING:
        return qw_pdfc_put_string(out, object->value.string.data,
                                  object->value.string.size);
    case QW_PDF_NAME:
        return qw_pdfc_put_name(out, object->value.name);
    case QW_PDF_REF:
        return qw_pdfc_ref(state, doc_index, object, out);
    case QW_PDF_ARRAY:
        status = qw_buffer_append_byte(out, '[');
        for (i = 0; status == QW_STATUS_OK && i < object->value.array.count;
             i++) {
            if (i > 0u) {
                status = qw_buffer_append_byte(out, ' ');
            }
            if (status == QW_STATUS_OK) {
                status = qw_pdfc_value(state, doc_index,
                                       object->value.array.items[i], out);
            }
        }
        if (status == QW_STATUS_OK) {
            status = qw_buffer_append_byte(out, ']');
        }
        return status;
    case QW_PDF_DICT:
        return qw_pdfc_dict_body(state, doc_index, &object->value.dict, out,
                                 NULL, 0u);
    case QW_PDF_STREAM:
        return qw_pdfc_stream(state, doc_index, object, out);
    default:
        break;
    }
    return QW_STATUS_ERR_INTERNAL;
}

/* -------------------------------------------------------------- pages ----- */

static int qw_pdfc_build_page(QwPdfcState *state, QwPdfcPageRef *reference) {
    static const char *const skip[] = {
        "Type",   "Parent",  "Kids",     "Count", "Resources",
        "MediaBox", "Rotate", "Annots", "Contents"};
    QwPdfDocument *document = qw_pdfc_doc(state, reference->doc);
    const QwPdfPage *page;
    QwBuffer *out;
    size_t i;
    int status;
    if (document == NULL) {
        return QW_STATUS_ERR_INTERNAL;
    }
    page = qw_pdf_page(document, reference->page);
    if (page == NULL) {
        return QW_STATUS_ERR_INTERNAL;
    }
    status = qw_pdfc_reserve(state, reference->number + 1u);
    if (status != QW_STATUS_OK) {
        return status;
    }
    out = &state->bodies[reference->number];
    status = qw_pdfc_puts(out, "<<\n/Type /Page");
    if (status == QW_STATUS_OK) {
        status = qw_pdfc_printf(out, "\n/MediaBox [");
    }
    for (i = 0; status == QW_STATUS_OK && i < 4u; i++) {
        double value = i == 0u   ? page->media_x0
                       : i == 1u ? page->media_y0
                       : i == 2u ? page->media_x1
                                 : page->media_y1;
        if (i > 0u) {
            status = qw_buffer_append_byte(out, ' ');
        }
        if (status == QW_STATUS_OK) {
            status = qw_pdfc_put_real(out, value);
        }
    }
    if (status == QW_STATUS_OK) {
        status = qw_buffer_append_byte(out, ']');
    }
    if (status == QW_STATUS_OK && page->rotate != 0) {
        status = qw_pdfc_printf(out, "\n/Rotate %d", page->rotate);
    }
    if (status == QW_STATUS_OK && page->resources != NULL) {
        status = qw_pdfc_puts(out, "\n/Resources ");
        if (status == QW_STATUS_OK) {
            status = qw_pdfc_value(state, reference->doc, page->resources, out);
        }
    }
    {
        QwPdfObj *contents =
            qw_pdf_dict_get(document, page->dict, "Contents");
        if (status == QW_STATUS_OK && contents != NULL) {
            status = qw_pdfc_puts(out, "\n/Contents ");
            if (status == QW_STATUS_OK) {
                status = qw_pdfc_value(state, reference->doc, contents, out);
            }
        }
    }
    {
        QwPdfObj *annots = qw_pdf_dict_get(document, page->dict, "Annots");
        if (status == QW_STATUS_OK && annots != NULL) {
            status = qw_pdfc_puts(out, "\n/Annots ");
            if (status == QW_STATUS_OK) {
                status = qw_pdfc_value(state, reference->doc, annots, out);
            }
        }
    }
    /* Copy every other page-level entry verbatim (boxes, groups, metadata). */
    for (i = 0; status == QW_STATUS_OK && i < page->dict->value.dict.count;
         i++) {
        const char *key = page->dict->value.dict.entries[i].key;
        size_t s;
        int skipped = 0;
        for (s = 0; s < sizeof(skip) / sizeof(skip[0]); s++) {
            if (key != NULL && strcmp(key, skip[s]) == 0) {
                skipped = 1;
                break;
            }
        }
        if (skipped) {
            continue;
        }
        status = qw_pdfc_puts(out, "\n");
        if (status == QW_STATUS_OK) {
            status = qw_pdfc_put_name(out, key);
        }
        if (status == QW_STATUS_OK) {
            status = qw_buffer_append_byte(out, ' ');
        }
        if (status == QW_STATUS_OK) {
            status = qw_pdfc_value(state, reference->doc,
                                   page->dict->value.dict.entries[i].value,
                                   out);
        }
    }
    if (status == QW_STATUS_OK) {
        status = qw_pdfc_puts(out, "\n>>");
    }
    return status;
}

static int qw_pdfc_build_pages_tree(QwPdfcState *state) {
    QwBuffer *out;
    size_t i;
    int status;
    status = qw_pdfc_reserve(state, state->pages_tree + 1u);
    if (status != QW_STATUS_OK) {
        return status;
    }
    out = &state->bodies[state->pages_tree];
    status = qw_pdfc_printf(out, "<<\n/Type /Pages\n/Count %zu\n/Kids [",
                            state->page_count);
    for (i = 0; status == QW_STATUS_OK && i < state->page_count; i++) {
        status = qw_pdfc_printf(out, "%s%zu 0 R", i > 0u ? " " : "",
                                state->pages[i].number);
    }
    if (status == QW_STATUS_OK) {
        status = qw_pdfc_puts(out, "]\n>>");
    }
    return status;
}

static int qw_pdfc_build_catalog(QwPdfcState *state) {
    QwBuffer *out;
    int status = qw_pdfc_reserve(state, state->catalog + 1u);
    if (status != QW_STATUS_OK) {
        return status;
    }
    out = &state->bodies[state->catalog];
    if (state->outline_number != 0u) {
        status = qw_pdfc_printf(
            out, "<<\n/Type /Catalog\n/Pages %zu 0 R\n/Outlines %zu 0 R\n",
            state->pages_tree, state->outline_number);
        if (status != QW_STATUS_OK) return status;
        if (state->outline_dests_number != 0u) {
            status = qw_pdfc_printf(
                out, state->outline_dests_in_names
                         ? "/Names << /Dests %zu 0 R >>\n"
                         : "/Dests %zu 0 R\n",
                state->outline_dests_number);
            if (status != QW_STATUS_OK) return status;
        } else if (state->outline_dests_object != NULL) {
            status = qw_pdfc_puts(
                out, state->outline_dests_in_names
                         ? "/Names << /Dests "
                         : "/Dests ");
            if (status == QW_STATUS_OK) {
                status = qw_pdfc_value(state, 0u,
                                       state->outline_dests_object, out);
            }
            if (status == QW_STATUS_OK) {
                status = qw_pdfc_puts(
                    out, state->outline_dests_in_names ? " >>\n" : "\n");
            }
            if (status != QW_STATUS_OK) return status;
        }
        return qw_pdfc_puts(out, ">>");
    }
    return qw_pdfc_printf(out,
                          "<<\n/Type /Catalog\n/Pages %zu 0 R\n>>",
                          state->pages_tree);
}

/* --------------------------------------------------------------- write ---- */

static int qw_pdfc_emit(QwPdfcState *state, QwBuffer *out) {
    size_t *offsets;
    size_t i;
    size_t xref;
    int status = QW_STATUS_OK;
    offsets = (size_t *)calloc(state->object_count + 1u, sizeof(size_t));
    if (offsets == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    status = qw_pdfc_puts(out, "%PDF-1.7\n%\xE2\xE3\xCF\xD3\n");
    for (i = 1; status == QW_STATUS_OK && i <= state->object_count; i++) {
        offsets[i] = out->size;
        status = qw_pdfc_printf(out, "%zu 0 obj\n", i);
        if (status == QW_STATUS_OK) {
            status = qw_buffer_append(out, state->bodies[i].data,
                                      state->bodies[i].size);
        }
        if (status == QW_STATUS_OK) {
            status = qw_pdfc_puts(out, "\nendobj\n");
        }
    }
    xref = out->size;
    if (status == QW_STATUS_OK) {
        status = qw_pdfc_printf(out, "xref\n0 %zu\n0000000000 65535 f \n",
                                state->object_count + 1u);
    }
    for (i = 1; status == QW_STATUS_OK && i <= state->object_count; i++) {
        if (offsets[i] > 9999999999u) {
            status = QW_STATUS_ERR_RESOURCE_LIMIT;
            break;
        }
        status = qw_pdfc_printf(out, "%010zu 00000 n \n", offsets[i]);
    }
    if (status == QW_STATUS_OK) {
        status = qw_pdfc_printf(out,
                                "trailer\n<<\n/Size %zu\n/Root %zu 0 R",
                                state->object_count + 1u, state->catalog);
    }
    if (status == QW_STATUS_OK && state->info_number != 0u) {
        status = qw_pdfc_printf(out, "\n/Info %zu 0 R", state->info_number);
    }
    if (status == QW_STATUS_OK) {
        status = qw_pdfc_printf(out,
                                "\n>>\nstartxref\n%zu\n%%%%EOF\n", xref);
    }
    free(offsets);
    return status;
}

/* ------------------------------------------------------------- pipeline --- */

static void qw_pdfc_init_state(QwPdfcState *state, QwArena *arena,
                               QwReport *report) {
    memset(state, 0, sizeof(*state));
    state->arena = arena;
    state->report = report;
}

static void qw_pdfc_free_state(QwPdfcState *state) {
    size_t i;
    if (!state->borrow_docs) {
        for (i = 0; i < state->doc_count; i++) {
            qw_pdf_close(state->docs[i]);
        }
    }
    for (i = 0; i < state->object_capacity; i++) {
        qw_buffer_free(&state->bodies[i]);
    }
    free(state->bodies);
    free(state->object_doc);
    free(state->object_ptr);
    free(state->pages);
    free(state->docs);
    qw_pdfc_map_free(&state->page_numbers);
    qw_pdfc_map_free(&state->object_numbers);
    memset(state, 0, sizeof(*state));
}

static int qw_pdfc_open_document(QwPdfcState *state, const char *path,
                                 const QwLimits *limits, size_t *doc_index) {
    QwSource source;
    QwError error;
    QwPdfDocument *document = NULL;
    int status;
    qw_error_clear(&error);
    memset(&source, 0, sizeof(source));
    status = qw_source_file(path, &source, &error);
    if (status != QW_STATUS_OK) {
        if (state->report != NULL) {
            qw_report_set_error(state->report, &error);
        }
        return status;
    }
    status = qw_pdf_open(&source, limits, QW_REPAIR_R1, NULL, state->arena,
                         &document, state->report);
    qw_source_close(&source);
    if (status != QW_STATUS_OK || document == NULL) {
        if (status == QW_STATUS_OK) {
            status = QW_STATUS_ERR_FORMAT;
        }
        if (state->report != NULL) {
            QwError detail;
            qw_error_clear(&detail);
            qw_error_set(&detail, (QwStatus)status, "pdf/compose_open",
                         "cannot open a source PDF for composition");
            qw_error_set_location(&detail, path);
            qw_report_set_error(state->report, &detail);
        }
        return status;
    }
    if (qw_pdf_is_encrypted(document)) {
        if (state->report != NULL) {
            qw_report_add_error(
                state->report, QW_STATUS_ERR_SECURITY,
                "pdf/compose_encrypted",
                "encrypted PDFs cannot be merged or split; decrypt the source "
                "first");
        }
        qw_pdf_close(document);
        return QW_STATUS_ERR_SECURITY;
    }
    {
        QwPdfDocument **grown = (QwPdfDocument **)realloc(
            state->docs, (state->doc_count + 1u) * sizeof(QwPdfDocument *));
        if (grown == NULL) {
            qw_pdf_close(document);
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        state->docs = grown;
        state->docs[state->doc_count] = document;
        *doc_index = state->doc_count;
        state->doc_count++;
    }
    return QW_STATUS_OK;
}

static int qw_pdfc_add_page(QwPdfcState *state, size_t doc_index,
                            size_t page_index) {
    QwPdfcPageRef *grown = (QwPdfcPageRef *)realloc(
        state->pages, (state->page_count + 1u) * sizeof(QwPdfcPageRef));
    if (grown == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    state->pages = grown;
    state->pages[state->page_count].doc = doc_index;
    state->pages[state->page_count].page = page_index;
    state->pages[state->page_count].number = 0u;
    state->page_count++;
    return QW_STATUS_OK;
}

static int qw_pdfc_plan(QwPdfcState *state) {
    size_t i;
    size_t next = 1u;
    int status;
    if (state->page_count == 0u) {
        if (state->report != NULL) {
            qw_report_add_error(state->report, QW_STATUS_ERR_FORMAT,
                                "pdf/compose_no_pages",
                                "the composition selects no pages");
        }
        return QW_STATUS_ERR_FORMAT;
    }
    for (i = 0; i < state->page_count; i++) {
        state->pages[i].number = next++;
    }
    state->pages_tree = next++;
    state->catalog = next++;
    state->object_count = next - 1u;
    status = qw_pdfc_reserve(state, next);
    if (status != QW_STATUS_OK) {
        return status;
    }
    /* Map source page objects first so refs to pages resolve consistently. */
    for (i = 0; i < state->page_count; i++) {
        QwPdfcPageRef *reference = &state->pages[i];
        QwPdfDocument *document = qw_pdfc_doc(state, reference->doc);
        const QwPdfPage *page =
            document != NULL ? qw_pdf_page(document, reference->page) : NULL;
        if (page != NULL && page->dict != NULL && page->dict->object_number > 0) {
            status = qw_pdfc_map_put(&state->page_numbers, reference->doc,
                                     page->dict->object_number,
                                     reference->number);
            if (status != QW_STATUS_OK) {
                return status;
            }
        }
    }
    /* Pages that exist but were not selected map to 0 (refs become null). */
    for (i = 0; i < state->doc_count; i++) {
        QwPdfDocument *document = state->docs[i];
        size_t page_index;
        for (page_index = 0; page_index < qw_pdf_page_count(document);
             page_index++) {
            const QwPdfPage *page = qw_pdf_page(document, page_index);
            if (page == NULL || page->dict == NULL ||
                page->dict->object_number <= 0) {
                continue;
            }
            if (!qw_pdfc_map_get(&state->page_numbers, i,
                                 page->dict->object_number, NULL)) {
                status = qw_pdfc_map_put(&state->page_numbers, i,
                                         page->dict->object_number, 0u);
                if (status != QW_STATUS_OK) {
                    return status;
                }
            }
        }
    }
    for (i = 0; i < state->page_count; i++) {
        status = qw_pdfc_build_page(state, &state->pages[i]);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    status = qw_pdfc_build_pages_tree(state);
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = qw_pdfc_copy_outlines(state);
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = qw_pdfc_build_catalog(state);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (state->doc_count > 0u) {
        QwPdfDocument *first = state->docs[0];
        QwPdfObj *info =
            first->trailer != NULL
                ? qw_pdf_dict_get(first, first->trailer, "Info")
                : NULL;
        if (first->root != NULL &&
            (qw_pdf_dict_get(first, first->root, "Outlines") != NULL ||
             qw_pdf_dict_get(first, first->root, "AcroForm") != NULL ||
             qw_pdf_dict_get(first, first->root, "StructTreeRoot") != NULL)) {
            status = qw_pdfc_include_structure(state);
            if (status != QW_STATUS_OK) {
                return status;
            }
        }
        if (info != NULL) {
            size_t number = 0u;
            status = qw_pdfc_ensure(state, 0u, qw_pdf_resolve(first, info),
                                    &number);
            if (status != QW_STATUS_OK) {
                return status;
            }
            state->info_number = number;
        }
    }
    return QW_STATUS_OK;
}

/* Serializes every reserved object; called after discovery settles. */
static int qw_pdfc_finish_objects(QwPdfcState *state, QwBuffer *out) {
    size_t i = 1u;
    int status;
    for (;;) {
        size_t stable = state->object_count;
        for (; i <= stable; i++) {
            size_t doc_index = 0u;
            size_t d;
            if (state->object_ptr[i] == NULL || state->bodies[i].size != 0u) {
                continue;
            }
            for (d = 0; d < state->doc_count; d++) {
                if (state->docs[d] == state->object_doc[i]) {
                    doc_index = d;
                    break;
                }
            }
            status = qw_pdfc_body(state, doc_index, state->object_ptr[i],
                                  &state->bodies[i]);
            if (status != QW_STATUS_OK) {
                return status;
            }
        }
        if (stable == state->object_count) {
            break;
        }
    }
    return qw_pdfc_emit(state, out);
}

static int qw_pdfc_write_sink(QwSink *sink, QwBuffer *out, QwReport *report) {
    int status = qw_sink_write_all(sink, out->data, out->size);
    if (status == QW_STATUS_OK && report != NULL) {
        qw_report_metrics(report)->bytes_written = out->size;
    }
    return status;
}

static void qw_pdfc_limits(const QwPdfComposeOptions *options,
                           QwLimits *limits) {
    if (options != NULL && options->limits.max_bytes != 0u) {
        *limits = options->limits;
        limits->struct_size = sizeof(QwLimits);
        return;
    }
    memset(limits, 0, sizeof(*limits));
    qw_limits_init(limits);
}

void qw_pdf_compose_options_init(QwPdfComposeOptions *options) {
    if (options == NULL) {
        return;
    }
    memset(options, 0, sizeof(*options));
    options->struct_size = sizeof(*options);
    qw_limits_init(&options->limits);
}

QwStatus qw_pdf_merge(const char *const *utf8_paths, size_t count,
                 const QwPdfComposeOptions *options, QwSink *sink,
                 QwReport *report) {
    QwArena *arena;
    QwPdfcState state;
    QwLimits limits;
    QwBuffer out;
    size_t i;
    int status = QW_STATUS_OK;

    if (utf8_paths == NULL || count == 0u || sink == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    qw_pdfc_limits(options, &limits);
    arena = qw_arena_create(8192);
    if (arena == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    qw_pdfc_init_state(&state, arena, report);
    qw_buffer_init(&out);
    for (i = 0; i < count && status == QW_STATUS_OK; i++) {
        size_t doc_index = 0u;
        size_t page_index;
        status = qw_pdfc_open_document(&state, utf8_paths[i], &limits,
                                       &doc_index);
        if (status != QW_STATUS_OK) {
            break;
        }
        for (page_index = 0;
             page_index < qw_pdf_page_count(state.docs[doc_index]);
             page_index++) {
            status = qw_pdfc_add_page(&state, doc_index, page_index);
            if (status != QW_STATUS_OK) {
                break;
            }
        }
    }
    if (status == QW_STATUS_OK && limits.max_pages > 0u &&
        (uint64_t)state.page_count > limits.max_pages) {
        status = QW_STATUS_ERR_RESOURCE_LIMIT;
        if (report != NULL) {
            qw_report_add_error(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                                "pdf/compose_page_limit",
                                "the merged page count exceeds the configured "
                                "page limit");
        }
    }
    if (status == QW_STATUS_OK) {
        status = qw_pdfc_plan(&state);
    }
    if (status == QW_STATUS_OK) {
        status = qw_pdfc_finish_objects(&state, &out);
    }
    if (status == QW_STATUS_OK) {
        status = qw_pdfc_write_sink(sink, &out, report);
    }
    if (status == QW_STATUS_OK && report != NULL) {
        qw_report_metrics(report)->pages = state.page_count;
    }
    qw_buffer_free(&out);
    qw_pdfc_free_state(&state);
    qw_arena_destroy(arena);
    return status;
}

QwStatus qw_pdf_split(const char *utf8_path, size_t first_page, size_t last_page,
                 const QwPdfComposeOptions *options, QwSink *sink,
                 QwReport *report) {
    QwArena *arena;
    QwPdfcState state;
    QwLimits limits;
    QwBuffer out;
    size_t doc_index = 0u;
    size_t page_index;
    size_t total;
    size_t from;
    size_t to;
    int status;

    if (utf8_path == NULL || sink == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    qw_pdfc_limits(options, &limits);
    arena = qw_arena_create(8192);
    if (arena == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    qw_pdfc_init_state(&state, arena, report);
    qw_buffer_init(&out);
    status = qw_pdfc_open_document(&state, utf8_path, &limits, &doc_index);
    if (status != QW_STATUS_OK) {
        qw_buffer_free(&out);
        qw_pdfc_free_state(&state);
        qw_arena_destroy(arena);
        return status;
    }
    total = qw_pdf_page_count(state.docs[doc_index]);
    from = first_page == 0u ? 1u : first_page;
    to = last_page == 0u ? total : last_page;
    if (from == 0u || to < from || to > total) {
        if (report != NULL) {
            qw_report_add_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                                "pdf/page_range",
                                "the page range is outside the source PDF");
        }
        qw_buffer_free(&out);
        qw_pdfc_free_state(&state);
        qw_arena_destroy(arena);
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    for (page_index = from - 1u; page_index < to; page_index++) {
        status = qw_pdfc_add_page(&state, doc_index, page_index);
        if (status != QW_STATUS_OK) {
            break;
        }
    }
    if (status == QW_STATUS_OK) {
        status = qw_pdfc_plan(&state);
    }
    if (status == QW_STATUS_OK) {
        status = qw_pdfc_finish_objects(&state, &out);
    }
    if (status == QW_STATUS_OK) {
        status = qw_pdfc_write_sink(sink, &out, report);
    }
    if (status == QW_STATUS_OK && report != NULL) {
        qw_report_metrics(report)->pages = state.page_count;
    }
    qw_buffer_free(&out);
    qw_pdfc_free_state(&state);
    qw_arena_destroy(arena);
    return status;
}

#ifdef QW_PDF_EDIT_ENABLED
/*
 * Whole-document serializer for an already-open (and possibly edited) parsed
 * document. Reuses the composition pipeline, renumbering every reachable
 * object deterministically; original parsed objects keep their raw streams,
 * while newly created unfiltered stream objects (stream_offset == 0,
 * stream_decoded) are emitted from stream_data. The document is borrowed and
 * is not closed here.
 */
int qw_pdf_compose_write_document(QwPdfDocument *document, QwSink *sink,
                                  QwReport *report) {
    QwPdfcState state;
    QwBuffer out;
    size_t page_index;
    int status = QW_STATUS_OK;

    if (document == NULL || sink == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (qw_pdf_page_count(document) == 0u) {
        if (report != NULL) {
            qw_report_add_error(report, QW_STATUS_ERR_FORMAT,
                                "pdf/edit_no_pages",
                                "the document has no pages to serialize");
        }
        return QW_STATUS_ERR_FORMAT;
    }
    qw_pdfc_init_state(&state, document->arena, report);
    state.docs = (QwPdfDocument **)malloc(sizeof(QwPdfDocument *));
    if (state.docs == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    state.docs[0] = document;
    state.doc_count = 1u;
    state.borrow_docs = 1;
    qw_buffer_init(&out);
    for (page_index = 0; page_index < qw_pdf_page_count(document);
         page_index++) {
        status = qw_pdfc_add_page(&state, 0u, page_index);
        if (status != QW_STATUS_OK) {
            break;
        }
    }
    if (status == QW_STATUS_OK) {
        status = qw_pdfc_plan(&state);
    }
    if (status == QW_STATUS_OK) {
        status = qw_pdfc_finish_objects(&state, &out);
    }
    if (status == QW_STATUS_OK) {
        status = qw_pdfc_write_sink(sink, &out, report);
    }
    if (status == QW_STATUS_OK && report != NULL) {
        qw_report_metrics(report)->pages = state.page_count;
    }
    qw_buffer_free(&out);
    qw_pdfc_free_state(&state);
    return status;
}
#endif /* QW_PDF_EDIT_ENABLED */
