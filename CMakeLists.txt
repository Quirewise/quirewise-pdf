cmake_minimum_required(VERSION 3.21)
project(QuirewisePdf VERSION 0.9.0 LANGUAGES C)

option(QUIREWISE_BUILD_SHARED "Build Quirewise libraries as shared libraries" OFF)

if(QUIREWISE_BUILD_SHARED)
    set(QW_LIBRARY_TYPE SHARED)
else()
    set(QW_LIBRARY_TYPE STATIC)
endif()

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)

if(NOT TARGET Quirewise::Types)
    if(QUIREWISE_TYPES_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_TYPES_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quirewise-types")
    else()
        find_package(QuirewiseTypes CONFIG REQUIRED)
    endif()
endif()
if(NOT TARGET Quirewise::Deflate)
    if(QUIREWISE_DEFLATE_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_DEFLATE_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quirewise-deflate")
    else()
        find_package(QuirewiseDeflate CONFIG REQUIRED)
    endif()
endif()
if(NOT TARGET Quirewise::Crypto)
    if(QUIREWISE_CRYPTO_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_CRYPTO_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quirewise-crypto")
    else()
        find_package(QuirewiseCrypto CONFIG REQUIRED)
    endif()
endif()
if(NOT TARGET Quirewise::Core)
    if(QUIREWISE_CORE_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_CORE_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quirewise-core")
    else()
        find_package(QuirewiseCore CONFIG REQUIRED)
    endif()
endif()
# JBIG2 image streams are decoded and written by the standalone
# quirewise-jbig2 package (a sibling codec repository).
if(NOT TARGET Quirewise::Jbig2)
    if(QUIREWISE_JBIG2_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_JBIG2_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quirewise-jbig2")
    else()
        find_package(QuirewiseJbig2 CONFIG REQUIRED)
    endif()
endif()
# Fax (CCITT Group 3/4) streams come from the standalone package too.
if(NOT TARGET Quirewise::Ccitt)
    if(QUIREWISE_CCITT_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_CCITT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quirewise-ccitt")
    else()
        find_package(QuirewiseCcitt CONFIG REQUIRED)
    endif()
endif()
# DCTDecode images are decoded by the standalone JPEG package.
if(NOT TARGET Quirewise::Jpeg)
    if(QUIREWISE_JPEG_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_JPEG_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quirewise-jpeg")
    else()
        find_package(QuirewiseJpeg CONFIG REQUIRED)
    endif()
endif()
# Intermediate rasters travel through the IR as PNG; the codec is standalone.
if(NOT TARGET Quirewise::Png)
    if(QUIREWISE_PNG_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_PNG_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quirewise-png")
    else()
        find_package(QuirewisePng CONFIG REQUIRED)
    endif()
endif()
# JPX images decode through the standalone JPEG 2000 package.
if(NOT TARGET Quirewise::Jp2)
    if(QUIREWISE_JP2_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_JP2_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quirewise-jp2")
    else()
        find_package(QuirewiseJp2 CONFIG REQUIRED)
    endif()
endif()

find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(_qw_font_data "${CMAKE_CURRENT_BINARY_DIR}/font_data.c")
add_custom_command(
    OUTPUT "${_qw_font_data}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_font.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/font.ttf" "${_qw_font_data}"
        qw_pdf_embedded_font
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/font.ttf"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_font.py"
    VERBATIM)
set(_qw_cjk_data "${CMAKE_CURRENT_BINARY_DIR}/cjk_data.c")
add_custom_command(
    OUTPUT "${_qw_cjk_data}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_font.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/cjk.ttf" "${_qw_cjk_data}"
        qw_pdf_cjk_font
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/cjk.ttf"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_font.py"
    VERBATIM)
set(_qw_icc_data "${CMAKE_CURRENT_BINARY_DIR}/icc_data.c")
add_custom_command(
    OUTPUT "${_qw_icc_data}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_font.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/sRGB.icc" "${_qw_icc_data}"
        qw_pdf_srgb_icc
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/sRGB.icc"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_font.py"
    VERBATIM)

add_library(quirewise_pdf ${QW_LIBRARY_TYPE}
    "${_qw_font_data}"
    "${_qw_cjk_data}"
    "${_qw_icc_data}"
    src/pdf_object.c
    src/pdf_text.c
    src/pdf_ps.c
    src/pdf_encoding.c
    src/pdf_crypt.c
    src/pdf_provider.c
    src/pdf_write.c
    src/pdf_compose.c
    src/font/pdf_font.c
    src/font/pdf_cff.c
    src/pdf_glyph.c
    src/pdf_cff_glyph.c)
add_library(Quirewise::Pdf ALIAS quirewise_pdf)
set_target_properties(quirewise_pdf PROPERTIES
    EXPORT_NAME Pdf
    POSITION_INDEPENDENT_CODE ON
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)
target_compile_features(quirewise_pdf PUBLIC c_std_11)
target_include_directories(quirewise_pdf
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/font"
        "${CMAKE_CURRENT_BINARY_DIR}"
        )
target_link_libraries(quirewise_pdf
    PUBLIC Quirewise::Core
    PRIVATE $<BUILD_INTERFACE:Quirewise::Types Quirewise::Deflate Quirewise::Crypto>
    PRIVATE Quirewise::Jbig2
    PRIVATE Quirewise::Ccitt
    PRIVATE Quirewise::Jpeg
    PRIVATE Quirewise::Png
    PRIVATE Quirewise::Jp2)
if(NOT WIN32 AND NOT MSVC)
    # The rasteriser uses pow/sqrt from libm; static archives do not link it.
    target_link_libraries(quirewise_pdf INTERFACE m)
endif()

if(MSVC)
    target_compile_options(quirewise_pdf PRIVATE /W4)
else()
    target_compile_options(quirewise_pdf PRIVATE -Wall -Wextra -Wpedantic
        -Wshadow -Wstrict-prototypes -Wmissing-prototypes)
endif()

install(TARGETS quirewise_pdf EXPORT QuirewisePdfTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY include/ DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(EXPORT QuirewisePdfTargets
    FILE QuirewisePdfTargets.cmake
    NAMESPACE Quirewise::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/QuirewisePdf")

configure_package_config_file(
    cmake/QuirewisePdfConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewisePdfConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/QuirewisePdf")
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewisePdfConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}"
    COMPATIBILITY SameMajorVersion)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewisePdfConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewisePdfConfigVersion.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/QuirewisePdf")

if(BUILD_TESTING)
    add_executable(quirewise_pdf_write_test tests/pdf_write_test.c)
    target_compile_features(quirewise_pdf_write_test PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_write_test PRIVATE Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_write_test PRIVATE
        QW_PDF_PASSTHROUGH_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/minimal.pdf")
    add_test(NAME quirewise_pdf_write COMMAND quirewise_pdf_write_test)

    add_executable(quirewise_pdf_test tests/pdf_test.c)
    target_compile_features(quirewise_pdf_test PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_test PRIVATE Quirewise::Pdf)
    add_test(NAME quirewise_pdf COMMAND quirewise_pdf_test)

    add_executable(quirewise_pdf_encrypt_test tests/pdf_encrypt_test.c)
    target_compile_features(quirewise_pdf_encrypt_test PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_encrypt_test PRIVATE Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_encrypt_test PRIVATE
        QW_PDF_ENCRYPT_RC4="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/encrypted-rc4.pdf"
        QW_PDF_ENCRYPT_AES128="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/encrypted-aes128.pdf"
        QW_PDF_ENCRYPT_AES256="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/encrypted-aes256.pdf"
        QW_PDF_ENCRYPT_AES256_R5="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/encrypted-aes256-r5.pdf")
    add_test(NAME quirewise_pdf_encrypt COMMAND quirewise_pdf_encrypt_test)

    add_executable(quirewise_pdf_cff_glyph_test tests/pdf_cff_glyph_test.c)
    target_compile_features(quirewise_pdf_cff_glyph_test PRIVATE c_std_11)
    target_include_directories(quirewise_pdf_cff_glyph_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(quirewise_pdf_cff_glyph_test PRIVATE Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_cff_glyph_test PRIVATE
        QUIREWISE_CFF_MINIMAL="${CMAKE_CURRENT_SOURCE_DIR}/tests/data/cff/minimal.cff"
        QUIREWISE_CFF_HVCURVE="${CMAKE_CURRENT_SOURCE_DIR}/tests/data/cff/hvcurve.cff"
        QUIREWISE_CFF_CALLSUBR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data/cff/callsubr.cff")
    add_test(NAME quirewise_pdf_cff_glyph_test
             COMMAND quirewise_pdf_cff_glyph_test)

    add_executable(quirewise_pdf_glyph_test tests/pdf_glyph_test.c)
    target_compile_features(quirewise_pdf_glyph_test PRIVATE c_std_11)
    target_include_directories(quirewise_pdf_glyph_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(quirewise_pdf_glyph_test PRIVATE Quirewise::Pdf)
    add_test(NAME quirewise_pdf_glyph_test COMMAND quirewise_pdf_glyph_test)

    add_executable(quirewise_pdf_font_test tests/pdf_font_test.c)
    target_compile_features(quirewise_pdf_font_test PRIVATE c_std_11)
    target_include_directories(quirewise_pdf_font_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(quirewise_pdf_font_test PRIVATE Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_font_test PRIVATE
        QW_PDF_FONT_ASSET="${CMAKE_CURRENT_SOURCE_DIR}/assets/font.ttf")
    add_test(NAME quirewise_pdf_font COMMAND quirewise_pdf_font_test)

    add_executable(quirewise_pdf_real_test tests/pdf_real_test.c)
    target_compile_features(quirewise_pdf_real_test PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_real_test PRIVATE Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_real_test PRIVATE
        QW_PDF_SIMPLE_TOUNICODE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/simple-tounicode.pdf")
    add_test(NAME quirewise_pdf_real COMMAND quirewise_pdf_real_test)

    add_executable(quirewise_pdf_filter_test tests/pdf_filter_test.c)
    target_compile_features(quirewise_pdf_filter_test PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_filter_test PRIVATE Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_filter_test PRIVATE
        QW_PDF_FILTER_LZW="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/lzw.pdf"
        QW_PDF_FILTER_LZW_EARLY_ZERO="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/lzw_early_zero.pdf"
        QW_PDF_FILTER_RUNLENGTH="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/runlength.pdf"
        QW_PDF_FILTER_CHAIN="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/filter_chain.pdf")
    add_test(NAME quirewise_pdf_filter COMMAND quirewise_pdf_filter_test)

    add_executable(quirewise_pdf_text_test tests/pdf_text_test.c)
    target_compile_features(quirewise_pdf_text_test PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_text_test PRIVATE Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_text_test PRIVATE
        QW_PDF_SCALED_TEXT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/scaled_text.pdf"
        QW_PDF_KERNED_TEXT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kerned_text.pdf")
    add_test(NAME quirewise_pdf_text COMMAND quirewise_pdf_text_test)

    add_executable(quirewise_pdf_image_test tests/pdf_image_test.c)
    target_compile_features(quirewise_pdf_image_test PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_image_test PRIVATE Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_image_test PRIVATE
        QW_PDF_IMAGE_JPEG="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-jpeg.pdf"
        QW_PDF_IMAGE_DCT_DECODE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-dct-decode.pdf"
        QW_PDF_IMAGE_CMYK_JPEG="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-cmyk-jpeg.pdf"
        QW_PDF_IMAGE_GRAY16_MASK="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-gray16-mask.pdf"
        QW_PDF_IMAGE_DCT_SMASK_MASK="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-dct-smask-mask.pdf"
        QW_PDF_IMAGE_JPX_DECODE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-jpx-decode.pdf"
        QW_PDF_IMAGE_JPX_SMASK="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-jpx-smask.pdf"
        QW_PDF_PAGE_ROTATE90="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/page-rotate90.pdf"
        QW_PDF_PAGE_ROTATE270="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/page-rotate270.pdf"
        QW_PDF_SHADING_AXIAL="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shading-axial.pdf"
        QW_PDF_SHADING_RADIAL="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shading-radial.pdf"
        QW_PDF_FILL_RECT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/fill-rect.pdf"
        QW_PDF_FILL_TRIANGLE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/fill-triangle.pdf"
        QW_PDF_STROKE_RECT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/stroke-rect.pdf"
        QW_PDF_CLIP_FILL="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/clip-fill.pdf"
        QW_PDF_CLIP_IMAGE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/clip-image.pdf"
        QW_PDF_CROPBOX="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/cropbox.pdf"
        QW_PDF_DASH_LINE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/dash-line.pdf"
        QW_PDF_BEZIER_CIRCLE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bezier-circle.pdf"
        QW_PDF_TYPE3_GLYPH="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/type3-glyph.pdf"
        QW_PDF_TYPE3_TWO="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/type3-two.pdf"
        QW_PDF_TTF_TEXT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ttf-text.pdf"
        QW_PDF_CFF_TEXT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/cff-text.pdf"
        QW_PDF_TILING_PATTERN="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/tiling-pattern.pdf"
        QW_PDF_IMAGE_CHAIN="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-chain-a85-dct.pdf"
        QW_PDF_IMAGE_RGB16="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-raw-rgb16.pdf"
        QW_PDF_IMAGE_INDEXED8="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-indexed8.pdf"
        QW_PDF_IMAGE_INDEXED4_MASK="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-indexed4-mask.pdf"
        QW_PDF_IMAGE_INDEXED1="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-indexed1.pdf"
        QW_PDF_IMAGE_GRAY1="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-gray1-inverted.pdf"
        QW_PDF_IMAGE_LAB="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-lab.pdf"
        QW_PDF_IMAGE_CALRGB="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-calrgb.pdf"
        QW_PDF_IMAGE_CALGRAY="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-calgray.pdf"
        QW_PDF_IMAGE_SMASK="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-smask.pdf"
        QW_PDF_PAGE_REALS="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/page-reals.pdf"
        QW_PDF_IMAGE_G32D="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-ccitt-g32d.pdf"
        QW_PDF_IMAGE_INDEXED_LAB="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-indexed-lab.pdf"
        QW_PDF_IMAGE_INLINE_RAW="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-inline-raw.pdf"
        QW_PDF_IMAGE_INLINE_FLATE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-inline-flate.pdf"
        QW_PDF_IMAGE_INLINE_DCT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-inline-dct.pdf"
        QW_PDF_IMAGE_SEPARATION="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-separation.pdf"
        QW_PDF_IMAGE_DEVICEN="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-devicen.pdf"
        QW_PDF_IMAGE_TYPE4="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-type4.pdf"
        QW_PDF_IMAGE_CMYK="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-cmyk.pdf"
        QW_PDF_IMAGE_GROUP4="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-group4.pdf"
        QW_PDF_IMAGE_INDEXED_STREAM="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-indexed-stream.pdf"
        QW_PDF_IMAGE_ALPHA_SMASK="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-alpha-smask.pdf"
        QW_PDF_IMAGE_SMASK_DECODE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-smask-decode.pdf"
        QW_PDF_IMAGE_FLIP_H="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-flip-h.pdf"
        QW_PDF_IMAGE_FLIP_V="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-flip-v.pdf"
        QW_PDF_IMAGE_FLIP_BOTH="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-flip-both.pdf"
        QW_PDF_IMAGE_SMASK_1BIT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-smask-1bit.pdf"
        QW_PDF_IMAGE_SMASK_4BIT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-smask-4bit.pdf"
        QW_PDF_IMAGE_DCT_SMASK="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-dct-smask.pdf"
        QW_PDF_IMAGE_DCT_FLIP="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-dct-flip.pdf"
        QW_PDF_IMAGE_FILTER_HEX="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-filter-hex.pdf"
        QW_PDF_IMAGE_FILTER_LZW="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-filter-lzw.pdf"
        QW_PDF_IMAGE_FILTER_PREDICTOR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-filter-predictor.pdf"
        QW_PDF_IMAGE_MASK_KEY="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-mask-key.pdf"
        QW_PDF_IMAGE_STENCIL="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-stencil.pdf"
        QW_PDF_IMAGE_GRAY_DECODE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-gray-decode.pdf"
        QW_PDF_IMAGE_INLINE_DECODE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-inline-decode.pdf"
        QW_PDF_IMAGE_INLINE_CCITT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-inline-ccitt.pdf"
        QW_PDF_IMAGE_INLINE_STENCIL="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-inline-stencil.pdf"
        QW_PDF_IMAGE_INLINE_FILTER_ARRAY="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-inline-filter-array.pdf"
        QW_PDF_IMAGE_INLINE_INDEXED="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-inline-indexed.pdf"
        QW_PDF_IMAGE_INLINE_MASK="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-inline-mask.pdf"
        QW_PDF_IMAGE_INLINE_IM_MASK="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-inline-im-mask.pdf"
        QW_PDF_IMAGE_JPX="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-jpx.pdf")
    add_test(NAME quirewise_pdf_image COMMAND quirewise_pdf_image_test)

    add_executable(quirewise_pdf_encoding_test tests/pdf_encoding_test.c)
    target_compile_features(quirewise_pdf_encoding_test PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_encoding_test PRIVATE Quirewise::Pdf)
    add_test(NAME quirewise_pdf_encoding COMMAND quirewise_pdf_encoding_test)

    add_executable(quirewise_pdf_compose_test tests/pdf_compose_test.c)
    target_compile_features(quirewise_pdf_compose_test PRIVATE c_std_11)
    target_include_directories(quirewise_pdf_compose_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(quirewise_pdf_compose_test PRIVATE Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_compose_test PRIVATE
        QW_PDF_COMPOSE_MINIMAL="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/minimal.pdf"
        QW_PDF_COMPOSE_XREFSTREAM="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/xrefstream.pdf"
        QW_PDF_COMPOSE_COMPRESSED="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/compressed.pdf"
        QW_PDF_COMPOSE_ENCRYPTED="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/encrypted-rc4.pdf")
    add_test(NAME quirewise_pdf_compose COMMAND quirewise_pdf_compose_test)

    add_executable(quirewise_pdf_ccitt_test tests/pdf_ccitt_test.c)
    target_compile_features(quirewise_pdf_ccitt_test PRIVATE c_std_11)
    target_include_directories(quirewise_pdf_ccitt_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(quirewise_pdf_ccitt_test PRIVATE Quirewise::Pdf Quirewise::Types Quirewise::Deflate Quirewise::Crypto Quirewise::Ccitt Quirewise::Png)
    add_test(NAME quirewise_pdf_ccitt COMMAND quirewise_pdf_ccitt_test)
    add_executable(quirewise_pdf_jbig2_test tests/pdf_jbig2_test.c)
    target_compile_features(quirewise_pdf_jbig2_test PRIVATE c_std_11)
    target_include_directories(quirewise_pdf_jbig2_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(quirewise_pdf_jbig2_test PRIVATE Quirewise::Pdf Quirewise::Types Quirewise::Deflate Quirewise::Crypto Quirewise::Jbig2)
    target_compile_definitions(quirewise_pdf_jbig2_test PRIVATE
        QW_PDF_JBIG2_SYMBOL="${CMAKE_CURRENT_SOURCE_DIR}/../quirewise-jbig2/tests/data/jbig2/symbol-dict.jb2"
        QW_PDF_JBIG2_SYMBOL_PBM="${CMAKE_CURRENT_SOURCE_DIR}/../quirewise-jbig2/tests/data/jbig2/symbol-dict.pbm"
        QW_PDF_JBIG2_BENCH="${CMAKE_CURRENT_SOURCE_DIR}/../quirewise-jbig2/tests/data/jbig2/bench-baseline.jb2")
    add_test(NAME quirewise_pdf_jbig2 COMMAND quirewise_pdf_jbig2_test)
endif()

if(QUIREWISE_BUILD_SHARED AND WIN32)
    set_target_properties(quirewise_pdf PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
endif()

