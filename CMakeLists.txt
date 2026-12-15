cmake_minimum_required(VERSION 3.21)
project(QuirewisePdf VERSION 0.17.0 LANGUAGES C)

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
    src/pdf_pages.c
    src/pdf_document.c
    src/pdf_filter.c
    src/pdf_stream.c
    src/pdf_text.c
    src/pdf_text_content.c
    src/pdf_text_color.c
    src/pdf_text_image.c
    src/pdf_text_path.c
    src/pdf_text_font.c
    src/pdf_text_spacing.c
    src/pdf_text_shading.c
    src/pdf_ps.c
    src/pdf_encoding.c
    src/pdf_crypt.c
    src/pdf_provider.c
    src/pdf_write.c
    src/pdf_write_image.c
    src/pdf_write_document.c
    src/pdf_compose.c
    src/font/pdf_font.c
    src/font/pdf_cff.c
    src/font/pdf_cff2.c
    src/font/pdf_type1_glyph.c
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
    PUBLIC Quirewise::Core Quirewise::Types Quirewise::Deflate Quirewise::Crypto
           Quirewise::Jbig2 Quirewise::Ccitt Quirewise::Jpeg Quirewise::Png
           Quirewise::Jp2)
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
    target_include_directories(quirewise_pdf_encrypt_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(quirewise_pdf_encrypt_test PRIVATE Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_encrypt_test PRIVATE
        QW_PDF_ENCRYPT_RC4="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/encrypted-rc4.pdf"
        QW_PDF_ENCRYPT_AES128="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/encrypted-aes128.pdf"
        QW_PDF_ENCRYPT_AES256="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/encrypted-aes256.pdf"
        QW_PDF_ENCRYPT_AES256_R5="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/encrypted-aes256-r5.pdf"
        QW_PDF_ENCRYPT_UNENCRYPTED="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/minimal.pdf"
        QW_PDF_PERMISSIONS_ALLOWED="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/permissions-print-allowed.pdf"
        QW_PDF_PERMISSIONS_EMPTY_USER="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/permissions-empty-user.pdf"
        QW_PDF_PERMISSIONS_DENIED="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/permissions-print-denied.pdf"
        QW_PDF_PERMISSIONS_REDUCED="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/permissions-print-reduced.pdf")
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

    add_executable(quirewise_pdf_type1_test tests/pdf_type1_test.c)
    target_compile_features(quirewise_pdf_type1_test PRIVATE c_std_11)
    target_include_directories(quirewise_pdf_type1_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(quirewise_pdf_type1_test PRIVATE Quirewise::Pdf)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT MSVC)
        # GNU ld wraps malloc/realloc inside the static library so the test can
        # inject allocation failures without a test hook in the library.
        target_link_options(quirewise_pdf_type1_test PRIVATE
            "-Wl,--wrap=malloc" "-Wl,--wrap=realloc")
        target_compile_definitions(quirewise_pdf_type1_test PRIVATE
            QW_PDF_TYPE1_TEST_WRAP_ALLOC=1)
    endif()
    add_test(NAME quirewise_pdf_type1_test COMMAND quirewise_pdf_type1_test)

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

    add_executable(quirewise_pdf_raw_stream_test tests/pdf_raw_stream_test.c)
    target_compile_features(quirewise_pdf_raw_stream_test PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_raw_stream_test PRIVATE Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_raw_stream_test PRIVATE
        QW_PDF_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    add_test(NAME quirewise_pdf_raw_stream COMMAND quirewise_pdf_raw_stream_test)

    add_executable(quirewise_pdf_text_test tests/pdf_text_test.c)
    target_compile_features(quirewise_pdf_text_test PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_text_test PRIVATE Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_text_test PRIVATE
        QW_PDF_SCALED_TEXT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/scaled_text.pdf"
        QW_PDF_KERNED_TEXT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kerned_text.pdf")
    add_test(NAME quirewise_pdf_text COMMAND quirewise_pdf_text_test)

    add_executable(quirewise_pdf_tex_spacing_test tests/pdf_tex_spacing_test.c)
    target_compile_features(quirewise_pdf_tex_spacing_test PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_tex_spacing_test PRIVATE Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_tex_spacing_test PRIVATE
        QW_PDF_TEX_SPACING_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    add_test(NAME quirewise_pdf_tex_spacing
             COMMAND quirewise_pdf_tex_spacing_test)

    add_executable(quirewise_pdf_image_test tests/pdf_image_test.c)
    target_compile_features(quirewise_pdf_image_test PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_image_test PRIVATE Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_image_test PRIVATE
        QW_PDF_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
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

    add_executable(quirewise_pdf_lifecycle_test tests/pdf_lifecycle_test.c)
    target_compile_features(quirewise_pdf_lifecycle_test PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_lifecycle_test PRIVATE Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_lifecycle_test PRIVATE
        QW_PDF_LIFECYCLE_MINIMAL="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/minimal.pdf"
        QW_PDF_LIFECYCLE_PATTERN="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/tiling-pattern.pdf")
    add_test(NAME quirewise_pdf_lifecycle COMMAND quirewise_pdf_lifecycle_test)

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
    if(QUIREWISE_JBIG2_SOURCE_DIR)
        set(_qw_jbig2_test_data "${QUIREWISE_JBIG2_SOURCE_DIR}/tests/data/jbig2")
    else()
        set(_qw_jbig2_test_data "${CMAKE_CURRENT_SOURCE_DIR}/../quirewise-jbig2/tests/data/jbig2")
    endif()
    file(TO_CMAKE_PATH "${_qw_jbig2_test_data}" _qw_jbig2_test_data)
    target_compile_definitions(quirewise_pdf_jbig2_test PRIVATE
        QW_PDF_JBIG2_SYMBOL="${_qw_jbig2_test_data}/symbol-dict.jb2"
        QW_PDF_JBIG2_SYMBOL_PBM="${_qw_jbig2_test_data}/symbol-dict.pbm"
        QW_PDF_JBIG2_BENCH="${_qw_jbig2_test_data}/bench-baseline.jb2")
    add_test(NAME quirewise_pdf_jbig2 COMMAND quirewise_pdf_jbig2_test)
endif()

if(QUIREWISE_BUILD_SHARED AND WIN32)
    set_target_properties(quirewise_pdf PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
endif()
