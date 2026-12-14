#ifndef QW_PDF_CFF_PRIVATE_H
#define QW_PDF_CFF_PRIVATE_H

/* Shared CFF 1 helpers used by the CFF2 conversion unit. Translation-unit
 * internals of the PDF package, not installed API. */

#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) && !defined(_WIN32)
#define QW_PDF_CFF_LOCAL __attribute__((visibility("hidden")))
#else
#define QW_PDF_CFF_LOCAL
#endif

QW_PDF_CFF_LOCAL uint16_t cff_u16(const uint8_t *p);
QW_PDF_CFF_LOCAL uint32_t cff_u32(const uint8_t *p);
QW_PDF_CFF_LOCAL void cff_put_u32(uint8_t *p, uint32_t value);
QW_PDF_CFF_LOCAL uint32_t cff_read_offset(const uint8_t *p, unsigned size);
QW_PDF_CFF_LOCAL void cff_write_offset(uint8_t *p, uint32_t value,
                                       unsigned size);
QW_PDF_CFF_LOCAL int cff_dict_operands(const uint8_t *dict, size_t size,
                                       unsigned op, uint32_t *values,
                                       size_t *value_count);
QW_PDF_CFF_LOCAL uint32_t sfnt_checksum(const uint8_t *data, size_t length);
QW_PDF_CFF_LOCAL size_t align4(size_t value);

#endif /* QW_PDF_CFF_PRIVATE_H */
