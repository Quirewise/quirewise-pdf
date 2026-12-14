/* PDF colour spaces and Function evaluation: Device, ICCBased, CalRGB,
 * CalGray, Lab and sampled/exponential functions. */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_text_private.h"

/* Resolves DeviceGray/RGB/CMYK and ICCBased colour spaces. Returns the
 * component count and stores a kind (1 gray, 2 RGB, 3 CMYK). */
QW_PDF_TEXT_LOCAL int qw_pdf_color_space_info(QwPdfDocument *document, QwPdfObj *space,
                                   int *out_kind) {
    const char *name = qw_pdf_obj_name(document, space);
    if (name != NULL) {
        if (strcmp(name, "DeviceGray") == 0) {
            *out_kind = 1;
            return 1;
        }
        if (strcmp(name, "DeviceRGB") == 0) {
            *out_kind = 2;
            return 3;
        }
        if (strcmp(name, "DeviceCMYK") == 0) {
            *out_kind = 3;
            return 4;
        }
        return 0;
    }
    if (space != NULL && space->kind == QW_PDF_ARRAY) {
        QwPdfObj *family = qw_pdf_array_get(document, space, 0);
        const char *family_name = qw_pdf_obj_name(document, family);
        if (family_name != NULL && strcmp(family_name, "ICCBased") == 0) {
            QwPdfObj *profile = qw_pdf_array_get(document, space, 1);
            long long count = qw_pdf_obj_int(
                document, qw_pdf_dict_get(document, profile, "N"), 0);
            if (count == 1) {
                *out_kind = 1;
                return 1;
            }
            if (count == 3) {
                *out_kind = 2;
                return 3;
            }
            if (count == 4) {
                *out_kind = 3;
                return 4;
            }
        }
    }
    return 0;
}

/* ------------------------------------------------------- colour spaces --- */

QW_PDF_TEXT_LOCAL void qw_pdf_cs_read_array(QwPdfDocument *document, QwPdfObj *dict,
                                 const char *key, double *out, size_t count,
                                 const double *fallback) {
    QwPdfObj *array;
    size_t index;
    for (index = 0u; index < count; ++index) {
        out[index] = fallback[index];
    }
    array = qw_pdf_dict_get(document, dict, key);
    if (array == NULL || array->kind != QW_PDF_ARRAY ||
        array->value.array.count < count) {
        return;
    }
    for (index = 0u; index < count; ++index) {
        out[index] = qw_pdf_obj_number(
            document, qw_pdf_array_get(document, array, index), out[index]);
    }
}

static uint8_t qw_pdf_cs_gamma_encode(double value) {
    if (value <= 0.0) return 0u;
    if (value >= 1.0) return 255u;
    if (value <= 0.0031308) {
        return (uint8_t)(value * 12.92 * 255.0 + 0.5);
    }
    return (uint8_t)((1.055 * pow(value, 1.0 / 2.4) - 0.055) * 255.0 + 0.5);
}

/* Evaluates a PDF Function (type 2 exponential or type 0 sampled with 8-bit
 * samples) for one or two inputs. Returns the output count or 0. */
QW_PDF_TEXT_LOCAL int qw_pdf_function_eval(QwPdfDocument *document, QwPdfObj *function,
                                const double *inputs, size_t input_count,
                                double *outputs, size_t max_outputs) {
    QwPdfObj *fn = qw_pdf_resolve(document, function);
    long long function_type;
    if (fn == NULL || inputs == NULL || input_count == 0u ||
        input_count > 2u) {
        return 0;
    }
    function_type = qw_pdf_obj_int(
        document, qw_pdf_dict_get(document, fn, "FunctionType"), -1);
    if (function_type == 2) {
        QwPdfObj *c0_obj = qw_pdf_dict_get(document, fn, "C0");
        QwPdfObj *c1_obj = qw_pdf_dict_get(document, fn, "C1");
        size_t count = 1u;
        double n = qw_pdf_obj_number(
            document, qw_pdf_dict_get(document, fn, "N"), 1.0);
        double x = inputs[0];
        size_t index;
        if (c0_obj != NULL && c0_obj->kind == QW_PDF_ARRAY) {
            count = c0_obj->value.array.count;
        }
        if (count == 0u || count > max_outputs || count > 8u) return 0;
        if (n <= 0.0) return 0;
        if (x < 0.0) x = 0.0;
        if (x > 1.0) x = 1.0;
        for (index = 0u; index < count; ++index) {
            double c0 = qw_pdf_obj_number(
                document, qw_pdf_array_get(document, c0_obj, index), 0.0);
            double c1 = c1_obj != NULL
                ? qw_pdf_obj_number(
                      document, qw_pdf_array_get(document, c1_obj, index), 1.0)
                : 1.0;
            outputs[index] = c0 + pow(x, n) * (c1 - c0);
        }
        return (int)count;
    }
    if (function_type == 4) {
        QwPdfObj *range_obj = qw_pdf_dict_get(document, fn, "Range");
        size_t out_count = max_outputs;
        if (range_obj != NULL && range_obj->kind == QW_PDF_ARRAY &&
            range_obj->value.array.count % 2u == 0u &&
            range_obj->value.array.count / 2u <= max_outputs) {
            out_count = range_obj->value.array.count / 2u;
        }
        if (out_count == 0u) return 0;
        {
            double result[8];
            size_t index;
            if (!qw_pdf_ps_evaluate(document, fn, inputs, input_count, result,
                                    out_count)) {
                return 0;
            }
            for (index = 0u; index < out_count; ++index) {
                outputs[index] = result[index];
            }
        }
        return (int)out_count;
    }
    if (function_type == 0) {
        double domain[4] = {0.0, 1.0, 0.0, 1.0};
        double decode[8];
        QwPdfObj *size_obj = qw_pdf_dict_get(document, fn, "Size");
        QwPdfObj *range_obj = qw_pdf_dict_get(document, fn, "Range");
        long long sample_bits = qw_pdf_obj_int(
            document, qw_pdf_dict_get(document, fn, "BitsPerSample"), 8);
        size_t size1;
        size_t size2 = 1u;
        size_t out_count;
        size_t index;
        QwBuffer decoded;
        QwError error;
        if (sample_bits != 8) return 0;
        if (size_obj == NULL || size_obj->kind != QW_PDF_ARRAY ||
            size_obj->value.array.count < input_count ||
            size_obj->value.array.count > 2u || range_obj == NULL ||
            range_obj->kind != QW_PDF_ARRAY ||
            range_obj->value.array.count % 2u != 0u) {
            return 0;
        }
        size1 = (size_t)qw_pdf_obj_int(
            document, qw_pdf_array_get(document, size_obj, 0), 0);
        if (input_count == 2u) {
            size2 = (size_t)qw_pdf_obj_int(
                document, qw_pdf_array_get(document, size_obj, 1), 0);
        }
        out_count = range_obj->value.array.count / 2u;
        if (size1 == 0u || size1 > 4096u || size2 == 0u || size2 > 4096u ||
            size1 * size2 > 1u << 20 || out_count == 0u ||
            out_count > max_outputs || out_count > 4u) {
            return 0;
        }
        qw_pdf_cs_read_array(document, fn, "Domain", domain, input_count * 2u,
                             domain);
        for (index = 0u; index < 8u; index += 2u) {
            decode[index] = 0.0;
            decode[index + 1u] = 1.0;
        }
        qw_pdf_cs_read_array(document, fn, "Decode", decode, out_count * 2u,
                             decode);
        qw_buffer_init(&decoded);
        qw_error_clear(&error);
        if (qw_pdf_stream_decode_buffer(document, fn, NULL, 0, &decoded,
                                        &error) != QW_STATUS_OK ||
            decoded.size < size1 * size2 * out_count) {
            qw_buffer_free(&decoded);
            return 0;
        }
        {
            double position1;
            double fraction1;
            size_t base1;
            double width1 = domain[1] - domain[0];
            if (width1 <= 0.0) {
                qw_buffer_free(&decoded);
                return 0;
            }
            position1 =
                (inputs[0] - domain[0]) / width1 * (double)(size1 - 1u);
            if (position1 < 0.0) position1 = 0.0;
            if (position1 > (double)(size1 - 1u)) {
                position1 = (double)(size1 - 1u);
            }
            base1 = (size_t)position1;
            fraction1 = position1 - (double)base1;
            if (input_count == 2u) {
                double position2;
                double fraction2;
                size_t base2;
                double width2 = domain[3] - domain[2];
                if (width2 <= 0.0) {
                    qw_buffer_free(&decoded);
                    return 0;
                }
                position2 =
                    (inputs[1] - domain[2]) / width2 * (double)(size2 - 1u);
                if (position2 < 0.0) position2 = 0.0;
                if (position2 > (double)(size2 - 1u)) {
                    position2 = (double)(size2 - 1u);
                }
                base2 = (size_t)position2;
                fraction2 = position2 - (double)base2;
                for (index = 0u; index < out_count; ++index) {
                    size_t c00 = (base1 * size2 + base2) * out_count + index;
                    size_t c10 = ((base1 + 1u < size1 ? base1 + 1u : base1) *
                                      size2 + base2) * out_count + index;
                    size_t c01 = (base1 * size2 +
                                  (base2 + 1u < size2 ? base2 + 1u : base2)) *
                                     out_count + index;
                    size_t c11 = ((base1 + 1u < size1 ? base1 + 1u : base1) *
                                      size2 +
                                  (base2 + 1u < size2 ? base2 + 1u : base2)) *
                                     out_count + index;
                    double s00 = (double)decoded.data[c00] / 255.0;
                    double s10 = (double)decoded.data[c10] / 255.0;
                    double s01 = (double)decoded.data[c01] / 255.0;
                    double s11 = (double)decoded.data[c11] / 255.0;
                    double low = s00 + (s10 - s00) * fraction1;
                    double high = s01 + (s11 - s01) * fraction1;
                    double value = low + (high - low) * fraction2;
                    double lo = decode[index * 2u];
                    double hi = decode[index * 2u + 1u];
                    outputs[index] = lo + value * (hi - lo);
                }
            } else {
                for (index = 0u; index < out_count; ++index) {
                    size_t c0 = base1 * out_count + index;
                    size_t c1 = c0;
                    double low = (double)decoded.data[c0] / 255.0;
                    double high = low;
                    if (base1 + 1u < size1) {
                        c1 = (base1 + 1u) * out_count + index;
                        high = (double)decoded.data[c1] / 255.0;
                    }
                    low = decode[index * 2u] +
                          low * (decode[index * 2u + 1u] - decode[index * 2u]);
                    high = decode[index * 2u] +
                           high * (decode[index * 2u + 1u] -
                                   decode[index * 2u]);
                    outputs[index] = low + (high - low) * fraction1;
                }
            }
        }
        qw_buffer_free(&decoded);
        return (int)out_count;
    }
    return 0;
}

/* Bradford-adapts XYZ from the declared white point to D65, then sRGB. */
static void qw_pdf_cs_xyz_to_rgb(const double xyz[3],
                                 const double white[3], uint8_t out[3]) {
    static const double bradford[9] = {
        0.8951, 0.2664, -0.1614,
        -0.7502, 1.7135, 0.0367,
        0.0389, -0.0685, 1.0296
    };
    static const double inverse[9] = {
        0.9869929, -0.1470543, 0.1599627,
        0.4323053, 0.5183603, 0.0492912,
        -0.0085287, 0.0400428, 0.9684867
    };
    static const double d65[3] = {0.95047, 1.0, 1.08883};
    double src[3];
    double dst[3];
    double cone[3];
    double scale[3];
    double x;
    double y;
    double z;
    int row;
    for (row = 0; row < 3; ++row) {
        src[row] = bradford[row * 3] * white[0] +
                   bradford[row * 3 + 1] * white[1] +
                   bradford[row * 3 + 2] * white[2];
        dst[row] = bradford[row * 3] * d65[0] +
                   bradford[row * 3 + 1] * d65[1] +
                   bradford[row * 3 + 2] * d65[2];
        cone[row] = bradford[row * 3] * xyz[0] +
                    bradford[row * 3 + 1] * xyz[1] +
                    bradford[row * 3 + 2] * xyz[2];
    }
    for (row = 0; row < 3; ++row) {
        scale[row] = src[row] != 0.0 ? dst[row] / src[row] : 1.0;
        cone[row] *= scale[row];
    }
    x = inverse[0] * cone[0] + inverse[1] * cone[1] + inverse[2] * cone[2];
    y = inverse[3] * cone[0] + inverse[4] * cone[1] + inverse[5] * cone[2];
    z = inverse[6] * cone[0] + inverse[7] * cone[1] + inverse[8] * cone[2];
    {
        double r = 3.2406 * x - 1.5372 * y - 0.4986 * z;
        double g = -0.9689 * x + 1.8758 * y + 0.0415 * z;
        double b = 0.0557 * x - 0.2040 * y + 1.0570 * z;
        out[0] = qw_pdf_cs_gamma_encode(r);
        out[1] = qw_pdf_cs_gamma_encode(g);
        out[2] = qw_pdf_cs_gamma_encode(b);
    }
}

static double qw_pdf_cs_lab_inverse(double t) {
    double cube = t * t * t;
    return cube > 0.008856 ? cube : (t - 16.0 / 116.0) / 7.787;
}

QW_PDF_TEXT_LOCAL void qw_pdf_cs_lab_to_rgb(double l, double a, double b,
                                 const double white[3], uint8_t out[3]) {
    double fy = (l + 16.0) / 116.0;
    double fx = fy + a / 500.0;
    double fz = fy - b / 200.0;
    double xyz[3];
    xyz[0] = white[0] * qw_pdf_cs_lab_inverse(fx);
    xyz[1] = white[1] * qw_pdf_cs_lab_inverse(fy);
    xyz[2] = white[2] * qw_pdf_cs_lab_inverse(fz);
    qw_pdf_cs_xyz_to_rgb(xyz, white, out);
}

QW_PDF_TEXT_LOCAL void qw_pdf_cs_calrgb_to_rgb(double r, double g, double b,
                                    const double white[3],
                                    const double matrix[9], int has_matrix,
                                    const double gamma[3], uint8_t out[3]) {
    double lr = pow(r, gamma[0]);
    double lg = pow(g, gamma[1]);
    double lb = pow(b, gamma[2]);
    double xyz[3];
    if (has_matrix) {
        xyz[0] = matrix[0] * lr + matrix[1] * lg + matrix[2] * lb;
        xyz[1] = matrix[3] * lr + matrix[4] * lg + matrix[5] * lb;
        xyz[2] = matrix[6] * lr + matrix[7] * lg + matrix[8] * lb;
    } else {
        xyz[0] = lr * white[0];
        xyz[1] = lg * white[1];
        xyz[2] = lb * white[2];
    }
    qw_pdf_cs_xyz_to_rgb(xyz, white, out);
}

QW_PDF_TEXT_LOCAL void qw_pdf_cs_calgray_to_rgb(double value, const double white[3],
                                     double gamma, uint8_t out[3]) {
    double y = pow(value, gamma);
    double xyz[3];
    xyz[0] = y * white[0];
    xyz[1] = y * white[1];
    xyz[2] = y * white[2];
    qw_pdf_cs_xyz_to_rgb(xyz, white, out);
}
