cmake_minimum_required(VERSION 3.21)
project(QuirewisePdf VERSION 0.19.0 LANGUAGES C)

if(MSVC)
    add_compile_options($<$<COMPILE_LANGUAGE:C>:/experimental:c11atomics> /utf-8)
endif()

option(QUIREWISE_BUILD_SHARED "Build Quirewise libraries as shared libraries" OFF)

# Optional M2 positioned-page dialect. Off by default: the default library,
# its public headers, exports and ABI stay exactly as before.
option(QUIREWISE_PDF_BUILD_IR
       "Build the optional QWIR positioned-page PDF dialect (Quirewise::PdfIr)" OFF)
set(QUIREWISE_IR_SOURCE_DIR "" CACHE PATH
    "quirewise-ir source tree used by the optional PDF dialect")
# Optional M3 PDF editing model. Off by default: the default library, its
# public headers, exports and ABI stay exactly as before.
option(QUIREWISE_PDF_BUILD_EDIT
       "Build the optional in-memory PDF editing model (Quirewise::PdfEdit)" OFF)
# Optional M8-ALG3 Gray8 PDF scan deskew (requires EDIT). Off by default:
# without it the scan API is present but returns pdf/scan_not_built.
option(QUIREWISE_PDF_BUILD_SCAN
       "Build optional Gray8 PDF scan deskew using ImgProc and Vision" OFF)
set(QUIREWISE_IMGPROC_SOURCE_DIR "" CACHE PATH
    "quirewise-imgproc source tree used when QUIREWISE_PDF_BUILD_SCAN is ON")
set(QUIREWISE_VISION_SOURCE_DIR "" CACHE PATH
    "quirewise-vision source tree used when QUIREWISE_PDF_BUILD_SCAN is ON")
if(QUIREWISE_PDF_BUILD_SCAN AND NOT QUIREWISE_PDF_BUILD_EDIT)
    message(FATAL_ERROR
        "QUIREWISE_PDF_BUILD_SCAN requires QUIREWISE_PDF_BUILD_EDIT=ON")
endif()
# Optional M4 A1 on-demand positioned-text page project (Quirewise::PdfPaged).
# Off by default: the default library, installed headers, exports and ABI stay
# exactly as before.
option(QUIREWISE_PDF_BUILD_PAGED
       "Build the optional QWP-backed on-demand PDF page project (Quirewise::PdfPaged)" OFF)
# Optional M4 standalone geometry implementation for display mappings.  Off
# by default: the pre-M4 in-package implementation and ABI remain unchanged.
option(QUIREWISE_PDF_USE_GEOMETRY
       "Use the standalone Quirewise::Geometry package for display mappings" OFF)
set(QUIREWISE_GEOMETRY_SOURCE_DIR "" CACHE PATH
    "quirewise-geometry source tree used when QUIREWISE_PDF_USE_GEOMETRY is ON")
option(QUIREWISE_PDF_USE_UNICODE
       "Use the standalone Quirewise::Unicode package for character properties" OFF)
set(QUIREWISE_UNICODE_SOURCE_DIR "" CACHE PATH
    "quirewise-unicode source tree used when QUIREWISE_PDF_USE_UNICODE is ON")
option(QUIREWISE_PDF_USE_UNICODE_NORMALIZATION
       "Use Quirewise::Unicode to NFC-normalize generated Flow prose and metadata" OFF)
option(QUIREWISE_PDF_USE_SHAPING
       "Use the standalone Quirewise::Shaping package for cluster logical ordering" OFF)
set(QUIREWISE_SHAPING_SOURCE_DIR "" CACHE PATH
    "quirewise-shaping source tree used when QUIREWISE_PDF_USE_SHAPING is ON")
option(QUIREWISE_PDF_USE_FONT
       "Use the standalone Quirewise::Font package for TrueType glyph data" OFF)
set(QUIREWISE_FONT_SOURCE_DIR "" CACHE PATH
    "quirewise-font source tree used when QUIREWISE_PDF_USE_FONT is ON")
option(QUIREWISE_PDF_USE_LAYOUT
       "Use standalone Quirewise::Layout for vertical glyph metrics" OFF)
set(QUIREWISE_LAYOUT_SOURCE_DIR "" CACHE PATH
    "quirewise-layout source tree used when QUIREWISE_PDF_USE_LAYOUT is ON")
option(QUIREWISE_PDF_USE_UAX14_LINE_BREAK
       "Split Flow prose runs at default UAX #14 line break opportunities (requires Layout and Unicode)" OFF)
if(QUIREWISE_PDF_USE_UAX14_LINE_BREAK AND
   (NOT QUIREWISE_PDF_USE_LAYOUT OR NOT QUIREWISE_PDF_USE_UNICODE))
    message(FATAL_ERROR
        "QUIREWISE_PDF_USE_UAX14_LINE_BREAK requires QUIREWISE_PDF_USE_LAYOUT=ON and QUIREWISE_PDF_USE_UNICODE=ON")
endif()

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
# BMP images are decoded by the standalone BMP/DIB package; the writer uses
# its strict PDF compatibility profile.
if(NOT TARGET Quirewise::Bmp)
    if(QUIREWISE_BMP_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_BMP_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quirewise-bmp")
    else()
        find_package(QuirewiseBmp CONFIG REQUIRED)
    endif()
endif()

if(QUIREWISE_PDF_BUILD_IR OR QUIREWISE_PDF_BUILD_PAGED)
    if(NOT TARGET Quirewise::Ir)
        if(QUIREWISE_IR_SOURCE_DIR)
            # IR's install rules and (when BUILD_TESTING is ON) its registered
            # tests must be reachable by the parent's default build/install.
            add_subdirectory("${QUIREWISE_IR_SOURCE_DIR}"
                             "${CMAKE_CURRENT_BINARY_DIR}/quirewise-ir")
        else()
            find_package(QuirewiseIr CONFIG REQUIRED)
        endif()
    endif()
endif()

if(QUIREWISE_PDF_USE_GEOMETRY)
    if(NOT TARGET Quirewise::Geometry)
        if(QUIREWISE_GEOMETRY_SOURCE_DIR)
            # Geometry is an embedded implementation dependency here; its
            # standalone tests/install-consumer are not part of the PDF suite.
            set(BUILD_TESTING OFF)
            add_subdirectory("${QUIREWISE_GEOMETRY_SOURCE_DIR}"
                             "${CMAKE_CURRENT_BINARY_DIR}/quirewise-geometry"
                             )
            unset(BUILD_TESTING)
        else()
            find_package(QuirewiseGeometry CONFIG REQUIRED)
        endif()
    endif()
endif()

if(QUIREWISE_PDF_USE_UNICODE OR QUIREWISE_PDF_USE_UNICODE_NORMALIZATION OR QUIREWISE_PDF_USE_UAX14_LINE_BREAK)
    if(NOT TARGET Quirewise::Unicode)
        if(QUIREWISE_UNICODE_SOURCE_DIR)
            set(BUILD_TESTING OFF)
            add_subdirectory("${QUIREWISE_UNICODE_SOURCE_DIR}"
                             "${CMAKE_CURRENT_BINARY_DIR}/quirewise-unicode"
                             )
            unset(BUILD_TESTING)
        else()
            find_package(QuirewiseUnicode CONFIG REQUIRED)
        endif()
    endif()
endif()

if(QUIREWISE_PDF_USE_SHAPING)
    if(NOT TARGET Quirewise::Shaping)
        if(QUIREWISE_SHAPING_SOURCE_DIR)
            set(BUILD_TESTING OFF)
            add_subdirectory("${QUIREWISE_SHAPING_SOURCE_DIR}"
                             "${CMAKE_CURRENT_BINARY_DIR}/quirewise-shaping"
                             )
            unset(BUILD_TESTING)
        else()
            find_package(QuirewiseShaping CONFIG REQUIRED)
        endif()
    endif()
endif()

if(QUIREWISE_PDF_USE_FONT)
    if(NOT TARGET Quirewise::Font)
        if(QUIREWISE_FONT_SOURCE_DIR)
            set(BUILD_TESTING OFF)
            add_subdirectory("${QUIREWISE_FONT_SOURCE_DIR}"
                             "${CMAKE_CURRENT_BINARY_DIR}/quirewise-font"
                             )
            unset(BUILD_TESTING)
        else()
            find_package(QuirewiseFont CONFIG REQUIRED)
        endif()
    endif()
endif()
if(QUIREWISE_PDF_USE_LAYOUT)
    if(NOT TARGET Quirewise::Layout)
        if(QUIREWISE_LAYOUT_SOURCE_DIR)
            set(BUILD_TESTING OFF)
            add_subdirectory("${QUIREWISE_LAYOUT_SOURCE_DIR}"
                             "${CMAKE_CURRENT_BINARY_DIR}/quirewise-layout"
                             )
            unset(BUILD_TESTING)
        else()
            find_package(QuirewiseLayout CONFIG REQUIRED)
        endif()
    endif()
endif()

# ALG3 L2 scan deskew: PDF remains buildable without ImgProc/Vision; the
# optional feature adds them explicitly.  Only pdf_edit_scan.c uses them.
if(QUIREWISE_PDF_BUILD_SCAN)
    if(NOT TARGET Quirewise::Imgproc)
        if(QUIREWISE_IMGPROC_SOURCE_DIR)
            set(BUILD_TESTING OFF)
            add_subdirectory("${QUIREWISE_IMGPROC_SOURCE_DIR}"
                             "${CMAKE_CURRENT_BINARY_DIR}/quirewise-imgproc")
            unset(BUILD_TESTING)
        else()
            find_package(QuirewiseImgproc 0.1 CONFIG REQUIRED)
        endif()
    endif()
    if(NOT TARGET Quirewise::Vision)
        if(QUIREWISE_VISION_SOURCE_DIR)
            set(BUILD_TESTING OFF)
            add_subdirectory("${QUIREWISE_VISION_SOURCE_DIR}"
                             "${CMAKE_CURRENT_BINARY_DIR}/quirewise-vision")
            unset(BUILD_TESTING)
        else()
            find_package(QuirewiseVision 0.1 CONFIG REQUIRED)
        endif()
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
set(_qw_arabic_data "${CMAKE_CURRENT_BINARY_DIR}/arabic_data.c")
add_custom_command(
    OUTPUT "${_qw_arabic_data}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_font.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/arabic.ttf" "${_qw_arabic_data}"
        qw_pdf_arabic_font
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/arabic.ttf"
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

set(QW_PDF_COMPLEX_ORDER_SOURCE src/pdf_complex_order.c)
if(QUIREWISE_PDF_USE_SHAPING)
    set(QW_PDF_COMPLEX_ORDER_SOURCE src/pdf_complex_order_shaping.c)
endif()
set(QW_PDF_GLYPH_SOURCE src/pdf_glyph.c)
set(QW_PDF_CFF_GLYPH_SOURCE src/pdf_cff_glyph.c)
set(QW_PDF_TYPE1_GLYPH_SOURCE src/font/pdf_type1_glyph.c)
set(QW_PDF_STANDARD14_SOURCE src/font/pdf_font_standard14.c)
set(QW_PDF_FONT_WIDTHS_SOURCE src/font/pdf_font_widths.c)
if(QUIREWISE_PDF_USE_FONT)
    set(QW_PDF_GLYPH_SOURCE src/pdf_glyph_fontlib.c)
    set(QW_PDF_CFF_GLYPH_SOURCE src/pdf_cff_glyph_fontlib.c)
    set(QW_PDF_TYPE1_GLYPH_SOURCE src/font/pdf_type1_glyph_fontlib.c)
    set(QW_PDF_STANDARD14_SOURCE src/font/pdf_font_standard14_fontlib.c)
    set(QW_PDF_FONT_WIDTHS_SOURCE src/font/pdf_font_widths_fontlib.c)
endif()
add_library(quirewise_pdf ${QW_LIBRARY_TYPE}
    "${_qw_font_data}"
    "${_qw_cjk_data}"
    "${_qw_arabic_data}"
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
    src/pdf_text_state.c
    src/pdf_horizontal_metrics.c
    src/pdf_vertical_metrics.c
    src/pdf_vertical_layout.c
    src/pdf_geometry.c
    src/pdf_horizontal_layout.c
    src/pdf_horizontal_interp.c
    src/pdf_horizontal_emit.c
    src/pdf_horizontal_ink.c
    src/pdf_complex_unicode.c
    src/pdf_complex_marked.c
    ${QW_PDF_COMPLEX_ORDER_SOURCE}
    src/pdf_complex_layout.c
    src/pdf_semantic.c
    src/pdf_semantic_images.c
    src/pdf_page_analysis.c
    src/pdf_page_scan.c
    src/pdf_page_scan_lex.c
    src/pdf_page_scan_paint.c
    src/pdf_page_structure.c
    src/pdf_page_classify.c
    src/pdf_page_summary.c
    src/pdf_page_copy.c
    src/pdf_reading_order.c
    src/pdf_reading_order_output.c
    src/pdf_reading_order_lines.c
    src/pdf_reading_order_roles.c
    src/pdf_reading_order_columns.c
    src/pdf_reading_order_blocks.c
    src/pdf_text_shading.c
    src/pdf_ps.c
    src/pdf_layout.c
    src/pdf_layout_util.c
    src/pdf_layout_builder.c
    src/pdf_layout_validate.c
    src/pdf_layout_snapshot.c
    src/pdf_encoding.c
    src/pdf_cmap.c
    src/pdf_cmap_parse.c
    src/pdf_string_source.c
    src/pdf_mapping_tables.c
    src/pdf_font_program.c
    src/pdf_font_mapping.c
    src/pdf_mapping_query.c
    src/pdf_crypt.c
    src/pdf_provider.c
    src/pdf_provider_project.c
    src/pdf_provider_project_records.c
    src/pdf_write.c
    src/pdf_write_image.c
    src/pdf_write_document.c
    src/pdf_compose.c
    src/font/pdf_font.c
    src/font/pdf_cff.c
    src/font/pdf_cff2.c
    ${QW_PDF_TYPE1_GLYPH_SOURCE}
    src/font/pdf_font_source.c
    src/font/pdf_font_source_fs.c
    src/font/pdf_font_source_index.c
    src/font/pdf_font_source_parse.c
    src/font/pdf_font_source_resolve.c
    ${QW_PDF_STANDARD14_SOURCE}
    src/font/pdf_font_selftype.c
    ${QW_PDF_FONT_WIDTHS_SOURCE}
    src/font/pdf_font_facebuf.c
    src/font/pdf_font_select.c
    src/pdf_layout_extract.c
    src/pdf_font_render.c
    ${QW_PDF_GLYPH_SOURCE}
    ${QW_PDF_CFF_GLYPH_SOURCE})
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
           Quirewise::Jp2 Quirewise::Bmp)
if(QUIREWISE_PDF_USE_GEOMETRY)
    target_link_libraries(quirewise_pdf PRIVATE Quirewise::Geometry)
    target_compile_definitions(quirewise_pdf PRIVATE QUIREWISE_PDF_USE_GEOMETRY=1)
endif()
if(QUIREWISE_PDF_USE_UNICODE OR QUIREWISE_PDF_USE_UNICODE_NORMALIZATION OR QUIREWISE_PDF_USE_UAX14_LINE_BREAK)
    target_link_libraries(quirewise_pdf PRIVATE Quirewise::Unicode)
endif()
if(QUIREWISE_PDF_USE_UNICODE)
    target_compile_definitions(quirewise_pdf PRIVATE QUIREWISE_PDF_USE_UNICODE=1)
endif()
if(QUIREWISE_PDF_USE_UNICODE_NORMALIZATION)
    target_compile_definitions(quirewise_pdf PRIVATE
        QUIREWISE_PDF_USE_UNICODE_NORMALIZATION=1)
endif()
if(QUIREWISE_PDF_USE_SHAPING)
    target_link_libraries(quirewise_pdf PRIVATE Quirewise::Shaping)
    target_compile_definitions(quirewise_pdf PRIVATE QUIREWISE_PDF_USE_SHAPING=1)
endif()
if(QUIREWISE_PDF_USE_FONT)
    target_link_libraries(quirewise_pdf PRIVATE Quirewise::Font)
    target_compile_definitions(quirewise_pdf PRIVATE QUIREWISE_PDF_USE_FONT=1)
endif()
if(QUIREWISE_PDF_USE_LAYOUT)
    target_link_libraries(quirewise_pdf PRIVATE Quirewise::Layout)
    target_compile_definitions(quirewise_pdf PRIVATE QUIREWISE_PDF_USE_LAYOUT=1)
endif()
if(QUIREWISE_PDF_USE_UAX14_LINE_BREAK)
    target_compile_definitions(quirewise_pdf PRIVATE
        QUIREWISE_PDF_USE_UAX14_LINE_BREAK=1)
endif()
if(QUIREWISE_PDF_BUILD_IR)
    # The writer internals are hidden in a shared PDF build, so the dialect is
    # compiled into the PDF library itself when enabled. Quirewise::PdfIr is
    # then the opt-in interface target: it links PDF plus the IR package and
    # exposes the public pdf_ir.h header.
    target_sources(quirewise_pdf PRIVATE src/pdf_ir.c)
    target_link_libraries(quirewise_pdf PUBLIC Quirewise::Ir)
    add_library(quirewise_pdf_ir INTERFACE)
    add_library(Quirewise::PdfIr ALIAS quirewise_pdf_ir)
    set_target_properties(quirewise_pdf_ir PROPERTIES EXPORT_NAME PdfIr)
    target_link_libraries(quirewise_pdf_ir INTERFACE
        Quirewise::Pdf Quirewise::Ir)
    target_include_directories(quirewise_pdf_ir INTERFACE
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
endif()
if(QUIREWISE_PDF_BUILD_PAGED AND NOT QUIREWISE_PDF_BUILD_IR)
    # PdfPaged is compiled into quirewise_pdf and uses the QWP container from
    # IR. The static archive does not link, so expose IR transitively.
    target_link_libraries(quirewise_pdf PUBLIC Quirewise::Ir)
endif()
if(QUIREWISE_PDF_BUILD_EDIT)
    # Like PdfIr, the editing model uses package-private parser/serializer
    # internals, so it is compiled into the PDF library when enabled. The
    # opt-in interface target links the PDF library and exposes pdf_edit.h.
    target_sources(quirewise_pdf PRIVATE src/pdf_edit.c src/pdf_edit_state.c
        src/pdf_edit_replace.c src/pdf_edit_image8.c src/pdf_edit_ctm.c
        src/pdf_edit_delete.c src/pdf_edit_project.c src/pdf_edit_text.c
        src/pdf_edit_scan.c src/pdf_edit_scan_geom.c src/pdf_edit_indexed.c)
    target_compile_definitions(quirewise_pdf PRIVATE QW_PDF_EDIT_ENABLED=1)
    if(QUIREWISE_PDF_BUILD_SCAN)
        target_link_libraries(quirewise_pdf PRIVATE Quirewise::Imgproc
            Quirewise::Vision)
        target_compile_definitions(quirewise_pdf PRIVATE QW_PDF_SCAN_ENABLED=1)
    endif()
    add_library(quirewise_pdf_edit INTERFACE)
    add_library(Quirewise::PdfEdit ALIAS quirewise_pdf_edit)
    set_target_properties(quirewise_pdf_edit PROPERTIES EXPORT_NAME PdfEdit)
    target_link_libraries(quirewise_pdf_edit INTERFACE Quirewise::Pdf)
    target_include_directories(quirewise_pdf_edit INTERFACE
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
endif()
if(QUIREWISE_PDF_BUILD_PAGED)
    # Like PdfIr, the paged adapter uses package-private extraction/geometry
    # internals and the public QWP API. Quirewise::PdfPaged is the opt-in
    # interface target linking PDF plus IR and exposing pdf_paged.h.
    target_sources(quirewise_pdf PRIVATE src/pdf_paged.c)
    add_library(quirewise_pdf_paged INTERFACE)
    add_library(Quirewise::PdfPaged ALIAS quirewise_pdf_paged)
    set_target_properties(quirewise_pdf_paged PROPERTIES EXPORT_NAME PdfPaged)
    target_link_libraries(quirewise_pdf_paged INTERFACE
        Quirewise::Pdf Quirewise::Ir)
    target_include_directories(quirewise_pdf_paged INTERFACE
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
endif()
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
if(QUIREWISE_PDF_BUILD_IR)
    install(TARGETS quirewise_pdf_ir EXPORT QuirewisePdfTargets)
    install(FILES include/quirewise/pdf/pdf_ir.h
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/quirewise/pdf")
endif()
if(QUIREWISE_PDF_BUILD_EDIT)
    install(TARGETS quirewise_pdf_edit EXPORT QuirewisePdfTargets)
    install(FILES include/quirewise/pdf/pdf_edit.h
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/quirewise/pdf")
endif()
if(QUIREWISE_PDF_BUILD_PAGED)
    install(TARGETS quirewise_pdf_paged EXPORT QuirewisePdfTargets)
    install(FILES include/quirewise/pdf/pdf_paged.h
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/quirewise/pdf")
endif()
# Package-private headers (include/quirewise/pdf/internal/) are compiled from
# the source tree only and are not part of the installed public surface.
install(DIRECTORY include/ DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
    PATTERN "internal" EXCLUDE
    PATTERN "pdf_edit.h" EXCLUDE
    PATTERN "pdf_paged.h" EXCLUDE)
# T05: bundled font programs are OFL-1.1; any distributed package must carry
# the license and the copyright notices of both assets.
install(FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/README.md"
    "${CMAKE_CURRENT_SOURCE_DIR}/CHANGELOG.md"
    "${CMAKE_CURRENT_SOURCE_DIR}/VERSION"
    "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/OFL.txt"
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/NOTICE-fonts.txt"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/QuirewisePdf")
install(EXPORT QuirewisePdfTargets
    FILE QuirewisePdfTargets.cmake
    NAMESPACE Quirewise::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/QuirewisePdf")

if(QUIREWISE_PDF_BUILD_IR OR QUIREWISE_PDF_BUILD_PAGED)
    set(QW_PDF_IR_FIND_DEPENDENCY "find_dependency(QuirewiseIr CONFIG)")
else()
    set(QW_PDF_IR_FIND_DEPENDENCY "")
endif()
if(QUIREWISE_PDF_USE_GEOMETRY)
    set(QW_PDF_GEOMETRY_FIND_DEPENDENCY "find_dependency(QuirewiseGeometry CONFIG)")
else()
    set(QW_PDF_GEOMETRY_FIND_DEPENDENCY "")
endif()
if(QUIREWISE_PDF_USE_UNICODE OR QUIREWISE_PDF_USE_UNICODE_NORMALIZATION OR QUIREWISE_PDF_USE_UAX14_LINE_BREAK)
    set(QW_PDF_UNICODE_FIND_DEPENDENCY "find_dependency(QuirewiseUnicode CONFIG)")
else()
    set(QW_PDF_UNICODE_FIND_DEPENDENCY "")
endif()
if(QUIREWISE_PDF_USE_SHAPING)
    set(QW_PDF_SHAPING_FIND_DEPENDENCY "find_dependency(QuirewiseShaping CONFIG)")
else()
    set(QW_PDF_SHAPING_FIND_DEPENDENCY "")
endif()
if(QUIREWISE_PDF_USE_FONT)
    set(QW_PDF_FONT_FIND_DEPENDENCY "find_dependency(QuirewiseFont CONFIG)")
else()
    set(QW_PDF_FONT_FIND_DEPENDENCY "")
endif()
if(QUIREWISE_PDF_USE_LAYOUT)
    set(QW_PDF_LAYOUT_FIND_DEPENDENCY "find_dependency(QuirewiseLayout CONFIG)")
else()
    set(QW_PDF_LAYOUT_FIND_DEPENDENCY "")
endif()
if(QUIREWISE_PDF_BUILD_SCAN)
    set(QW_PDF_SCAN_FIND_DEPENDENCY
        "find_dependency(QuirewiseImgproc 0.1 CONFIG)\nfind_dependency(QuirewiseVision 0.1 CONFIG)")
else()
    set(QW_PDF_SCAN_FIND_DEPENDENCY "")
endif()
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
    if(QUIREWISE_PDF_USE_UNICODE_NORMALIZATION)
        target_compile_definitions(quirewise_pdf_write_test PRIVATE
            QUIREWISE_PDF_USE_UNICODE_NORMALIZATION=1)
    endif()
    if(QUIREWISE_PDF_USE_UAX14_LINE_BREAK)
        target_compile_definitions(quirewise_pdf_write_test PRIVATE
            QUIREWISE_PDF_USE_UAX14_LINE_BREAK=1)
    endif()
    add_test(NAME quirewise_pdf_write COMMAND quirewise_pdf_write_test)

    add_executable(quirewise_pdf_flow_fallback_test tests/pdf_flow_fallback_test.c)
    target_compile_features(quirewise_pdf_flow_fallback_test PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_flow_fallback_test PRIVATE Quirewise::Pdf)
    if(QUIREWISE_PDF_USE_UNICODE_NORMALIZATION)
        target_compile_definitions(quirewise_pdf_flow_fallback_test PRIVATE
            QUIREWISE_PDF_USE_UNICODE_NORMALIZATION=1)
    endif()
    add_test(NAME quirewise_pdf_flow_fallback COMMAND quirewise_pdf_flow_fallback_test)

    add_executable(quirewise_pdf_flow_columns_test tests/pdf_flow_columns_test.c)
    target_compile_features(quirewise_pdf_flow_columns_test PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_flow_columns_test PRIVATE Quirewise::Pdf)
    if(QUIREWISE_PDF_USE_LAYOUT)
        target_compile_definitions(quirewise_pdf_flow_columns_test PRIVATE
            QUIREWISE_PDF_USE_LAYOUT=1)
    endif()
    add_test(NAME quirewise_pdf_flow_columns COMMAND quirewise_pdf_flow_columns_test)

    if(QUIREWISE_PDF_USE_LAYOUT AND QUIREWISE_PDF_USE_FONT AND QUIREWISE_PDF_USE_SHAPING)
        target_compile_definitions(quirewise_pdf_flow_fallback_test PRIVATE QW_TEST_FORWARD_SHAPING=1)
        add_executable(quirewise_pdf_forward_shape_test tests/pdf_forward_shape_test.c)
        target_compile_features(quirewise_pdf_forward_shape_test PRIVATE c_std_11)
        target_link_libraries(quirewise_pdf_forward_shape_test PRIVATE Quirewise::Pdf)
        if(QUIREWISE_PDF_USE_UAX14_LINE_BREAK)
            target_compile_definitions(quirewise_pdf_forward_shape_test PRIVATE
                QUIREWISE_PDF_USE_UAX14_LINE_BREAK=1)
        endif()
        add_test(NAME quirewise_pdf_forward_shape COMMAND quirewise_pdf_forward_shape_test)
    endif()

    if(QUIREWISE_PDF_BUILD_IR)
        add_executable(quirewise_pdf_ir_test tests/pdf_ir_test.c)
        target_compile_features(quirewise_pdf_ir_test PRIVATE c_std_11)
        target_link_libraries(quirewise_pdf_ir_test PRIVATE Quirewise::PdfIr)
        add_test(NAME quirewise_pdf_ir COMMAND quirewise_pdf_ir_test)
    endif()
    if(QUIREWISE_PDF_BUILD_PAGED)
        add_executable(quirewise_pdf_paged_test tests/pdf_paged_test.c)
        target_compile_features(quirewise_pdf_paged_test PRIVATE c_std_11)
        target_link_libraries(quirewise_pdf_paged_test PRIVATE Quirewise::PdfPaged)
        target_compile_definitions(quirewise_pdf_paged_test PRIVATE
            QW_PDF_PAGED_MULTIPAGE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/reading/t14_multipage.pdf"
            QW_PDF_PAGED_IMAGE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-page-multi.pdf"
            QW_PDF_PAGED_SHARED_TWO="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/two-pages-shared.pdf"
            QW_PDF_PAGED_RFC="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/real/pdf/rfc2616.pdf"
            QW_PDF_PAGED_FALLBACK="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/paged/fallback-bad-bits.pdf")
        add_test(NAME quirewise_pdf_paged COMMAND quirewise_pdf_paged_test)
    endif()

    if(QUIREWISE_PDF_BUILD_EDIT)
        add_executable(quirewise_pdf_edit_test tests/pdf_edit_test.c
            tests/pdf_edit_test_support.c tests/pdf_edit_test_ext.c
            tests/pdf_edit_test_rotate.c)
        target_compile_features(quirewise_pdf_edit_test PRIVATE c_std_11)
        target_link_libraries(quirewise_pdf_edit_test PRIVATE Quirewise::PdfEdit)
        target_compile_definitions(quirewise_pdf_edit_test PRIVATE
            QW_PDF_EDIT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit"
            QW_PDF_EDIT_SIMPLE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/simple-tounicode.pdf"
            QW_PDF_EDIT_RFC="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/real/pdf/rfc2616.pdf"
            QW_PDF_EDIT_JPEG="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-jpeg.pdf"
            QW_PDF_EDIT_ENCRYPTED="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/encrypted-rc4.pdf")
        add_test(NAME quirewise_pdf_edit COMMAND quirewise_pdf_edit_test)

        add_executable(quirewise_pdf_edit_text_test tests/pdf_edit_text_test.c)
        target_compile_features(quirewise_pdf_edit_text_test PRIVATE c_std_11)
        target_link_libraries(quirewise_pdf_edit_text_test PRIVATE Quirewise::PdfEdit)
        target_compile_definitions(quirewise_pdf_edit_text_test PRIVATE
            QW_PDF_EDIT_TEXT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit"
            QW_PDF_EDIT_TEXT_LAYOUT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/layout"
            QW_PDF_EDIT_TEXT_VERTICAL_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/vertical"
            QW_PDF_EDIT_TEXT_SIMPLE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/simple-tounicode.pdf"
            QW_PDF_EDIT_TEXT_RFC="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/real/pdf/rfc2616.pdf")
        add_test(NAME quirewise_pdf_edit_text COMMAND quirewise_pdf_edit_text_test)

        add_executable(quirewise_pdf_edit_d3_test tests/pdf_edit_d3_test.c)
        target_compile_features(quirewise_pdf_edit_d3_test PRIVATE c_std_11)
        target_link_libraries(quirewise_pdf_edit_d3_test PRIVATE Quirewise::PdfEdit)
        target_compile_definitions(quirewise_pdf_edit_d3_test PRIVATE
            QW_PDF_EDIT_TEXT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit"
            QW_PDF_EDIT_TEXT_LAYOUT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/layout"
            QW_PDF_EDIT_TEXT_VERTICAL_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/vertical"
            QW_PDF_EDIT_TEXT_SIMPLE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/simple-tounicode.pdf"
            QW_PDF_EDIT_TEXT_RFC="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/real/pdf/rfc2616.pdf")
        add_test(NAME quirewise_pdf_edit_d3 COMMAND quirewise_pdf_edit_d3_test)

        add_executable(quirewise_pdf_edit_project_test
            tests/pdf_edit_project_test.c)
        target_compile_features(quirewise_pdf_edit_project_test PRIVATE c_std_11)
        target_link_libraries(quirewise_pdf_edit_project_test
            PRIVATE Quirewise::PdfEdit)
        target_compile_definitions(quirewise_pdf_edit_project_test PRIVATE
            QW_PDF_EDIT_TEXT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit"
            QW_PDF_EDIT_TEXT_LAYOUT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/layout"
            QW_PDF_EDIT_TEXT_VERTICAL_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/vertical"
            QW_PDF_EDIT_TEXT_SIMPLE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/simple-tounicode.pdf"
            QW_PDF_EDIT_TEXT_RFC="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/real/pdf/rfc2616.pdf")
        add_test(NAME quirewise_pdf_edit_project
            COMMAND quirewise_pdf_edit_project_test)

        add_executable(quirewise_pdf_edit_alpha_test
            tests/pdf_edit_alpha_test.c)
        target_compile_features(quirewise_pdf_edit_alpha_test PRIVATE c_std_11)
        target_link_libraries(quirewise_pdf_edit_alpha_test
            PRIVATE Quirewise::PdfEdit)
        target_compile_definitions(quirewise_pdf_edit_alpha_test PRIVATE
            QW_PDF_EDIT_ALPHA_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/rgb-and-gray.pdf")
        add_test(NAME quirewise_pdf_edit_alpha
            COMMAND quirewise_pdf_edit_alpha_test)

        add_executable(quirewise_pdf_edit_gray_alpha_test
            tests/pdf_edit_gray_alpha_test.c)
        target_compile_features(quirewise_pdf_edit_gray_alpha_test PRIVATE c_std_11)
        target_link_libraries(quirewise_pdf_edit_gray_alpha_test
            PRIVATE Quirewise::PdfEdit)
        target_compile_definitions(quirewise_pdf_edit_gray_alpha_test PRIVATE
            QW_PDF_EDIT_GRAY_ALPHA_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/rgb-and-gray.pdf")
        add_test(NAME quirewise_pdf_edit_gray_alpha
            COMMAND quirewise_pdf_edit_gray_alpha_test)

        add_executable(quirewise_pdf_edit_scan_eligibility_test
            tests/pdf_edit_scan_eligibility_test.c)
        target_compile_features(quirewise_pdf_edit_scan_eligibility_test PRIVATE c_std_11)
        target_link_libraries(quirewise_pdf_edit_scan_eligibility_test
            PRIVATE Quirewise::PdfEdit)
        target_compile_definitions(quirewise_pdf_edit_scan_eligibility_test PRIVATE
            QW_PDF_EDIT_SCAN_GRAY="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-gray.pdf"
            QW_PDF_EDIT_SCAN_RGB_GRAY="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/rgb-and-gray.pdf")
        add_test(NAME quirewise_pdf_edit_scan_eligibility
            COMMAND quirewise_pdf_edit_scan_eligibility_test)

        if(QUIREWISE_PDF_BUILD_SCAN)
            add_executable(quirewise_pdf_edit_scan_deskew_test
                tests/pdf_edit_scan_deskew_test.c)
            target_compile_features(quirewise_pdf_edit_scan_deskew_test PRIVATE c_std_11)
            target_link_libraries(quirewise_pdf_edit_scan_deskew_test
                PRIVATE Quirewise::PdfEdit)
            target_compile_definitions(quirewise_pdf_edit_scan_deskew_test PRIVATE
                QW_PDF_EDIT_SCAN_SKEW="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-skew-gray.pdf"
                QW_PDF_EDIT_SCAN_BLANK="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-blank-gray.pdf"
                QW_PDF_EDIT_SCAN_RGB="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-rgb.pdf"
                QW_PDF_EDIT_SCAN_RGB_GRAY="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/rgb-and-gray.pdf")
            add_test(NAME quirewise_pdf_edit_scan_deskew
                COMMAND quirewise_pdf_edit_scan_deskew_test)

            add_executable(quirewise_pdf_edit_scan_expanded_test
                tests/pdf_edit_scan_expanded_test.c)
            target_compile_features(quirewise_pdf_edit_scan_expanded_test PRIVATE c_std_11)
            target_link_libraries(quirewise_pdf_edit_scan_expanded_test
                PRIVATE Quirewise::PdfEdit)
            target_compile_definitions(quirewise_pdf_edit_scan_expanded_test PRIVATE
                QW_PDF_EDIT_EXPANDED_SKEW="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-skew-gray.pdf"
                QW_PDF_EDIT_EXPANDED_BLANK="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-blank-gray.pdf"
                QW_PDF_EDIT_EXPANDED_RGB="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-rgb.pdf"
                QW_PDF_EDIT_EXPANDED_RGB_GRAY="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/rgb-and-gray.pdf")
            add_test(NAME quirewise_pdf_edit_scan_expanded
                COMMAND quirewise_pdf_edit_scan_expanded_test)

            include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/scan_tests.cmake")
        else()
            add_executable(quirewise_pdf_edit_scan_not_built_test
                tests/pdf_edit_scan_not_built_test.c)
            target_compile_features(quirewise_pdf_edit_scan_not_built_test PRIVATE c_std_11)
            target_link_libraries(quirewise_pdf_edit_scan_not_built_test
                PRIVATE Quirewise::PdfEdit)
            target_compile_definitions(quirewise_pdf_edit_scan_not_built_test PRIVATE
                QW_PDF_EDIT_SCAN_GRAY="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-gray.pdf")
            add_test(NAME quirewise_pdf_edit_scan_not_built
                COMMAND quirewise_pdf_edit_scan_not_built_test)
        endif()

        add_executable(quirewise_pdf_edit_jpeg_test
            tests/pdf_edit_jpeg_test.c)
        target_compile_features(quirewise_pdf_edit_jpeg_test PRIVATE c_std_11)
        target_link_libraries(quirewise_pdf_edit_jpeg_test
            PRIVATE Quirewise::PdfEdit)
        target_compile_definitions(quirewise_pdf_edit_jpeg_test PRIVATE
            QW_PDF_EDIT_JPEG_RGB="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/image-jpeg.pdf"
            QW_PDF_EDIT_JPEG_SHARED="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/two-pages-shared.pdf"
            QW_PDF_EDIT_JPEG_SCAN_GRAY="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-gray.pdf"
            QW_PDF_EDIT_JPEG_RGB_GRAY="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/rgb-and-gray.pdf"
            QW_PDF_EDIT_JPEG_NESTED="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/unsupported-and-nested.pdf")
        add_test(NAME quirewise_pdf_edit_jpeg
            COMMAND quirewise_pdf_edit_jpeg_test)
        add_executable(quirewise_pdf_edit_image_flags_test tests/pdf_edit_image_flags_test.c)
        target_compile_features(quirewise_pdf_edit_image_flags_test PRIVATE c_std_11)
        target_link_libraries(quirewise_pdf_edit_image_flags_test PRIVATE Quirewise::PdfEdit)
        target_compile_definitions(quirewise_pdf_edit_image_flags_test PRIVATE
            QW_PDF_EDIT_FLAGS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit"
            QW_PDF_EDIT_FLAG_FLIPPED="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/flipped-draw.pdf"
            QW_PDF_EDIT_FLAG_RGB_GRAY="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/rgb-and-gray.pdf")
        if(QUIREWISE_PDF_BUILD_SCAN)
            target_compile_definitions(quirewise_pdf_edit_image_flags_test PRIVATE QW_PDF_EDIT_FLAGS_SCAN=1)
        endif()
        add_test(NAME quirewise_pdf_edit_image_flags COMMAND quirewise_pdf_edit_image_flags_test)

        add_executable(quirewise_pdf_edit_scan_reframe_test
            tests/pdf_edit_scan_reframe_test.c)
        target_compile_features(quirewise_pdf_edit_scan_reframe_test PRIVATE c_std_11)
        target_link_libraries(quirewise_pdf_edit_scan_reframe_test
            PRIVATE Quirewise::PdfEdit)
        target_compile_definitions(quirewise_pdf_edit_scan_reframe_test PRIVATE
            QW_PDF_EDIT_REFRAME_INHERITED="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/reframe-inherited-crop.pdf"
            QW_PDF_EDIT_REFRAME_CROP_ONLY="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/reframe-crop-only.pdf"
            QW_PDF_EDIT_REFRAME_RGB_GRAY="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/rgb-and-gray.pdf")
        if(QUIREWISE_PDF_BUILD_SCAN)
            target_compile_definitions(quirewise_pdf_edit_scan_reframe_test PRIVATE
                QW_PDF_EDIT_REFRAME_SCAN=1
                QW_PDF_EDIT_REFRAME_SKEW="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-skew-gray.pdf")
        endif()
        add_test(NAME quirewise_pdf_edit_scan_reframe
            COMMAND quirewise_pdf_edit_scan_reframe_test)

        add_executable(quirewise_pdf_edit_resize_test
            tests/pdf_edit_resize_test.c)
        target_compile_features(quirewise_pdf_edit_resize_test PRIVATE c_std_11)
        target_link_libraries(quirewise_pdf_edit_resize_test
            PRIVATE Quirewise::PdfEdit)
        target_compile_definitions(quirewise_pdf_edit_resize_test PRIVATE
            QW_PDF_EDIT_RESIZE_SKEW="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-skew-gray.pdf"
            QW_PDF_EDIT_RESIZE_RGB_GRAY="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/rgb-and-gray.pdf")
        add_test(NAME quirewise_pdf_edit_resize
            COMMAND quirewise_pdf_edit_resize_test)
    endif()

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

    # The allocation-failure sweep relies on link-time malloc wrapping of the
    # in-process Type1 implementation. With the optional Font library shared,
    # outline allocations occur inside that DSO where --wrap cannot observe
    # them. Keep the wrapper proof with static Font; shared Font is exercised
    # by the functional glyph/raster suites.
    set(_qw_font_is_shared FALSE)
    if(QUIREWISE_PDF_USE_FONT)
        if(QUIREWISE_FONT_BUILD_SHARED)
            set(_qw_font_is_shared TRUE)
        elseif(TARGET Quirewise::Font)
            get_target_property(_qw_font_target_type Quirewise::Font TYPE)
            if(_qw_font_target_type STREQUAL "SHARED_LIBRARY")
                set(_qw_font_is_shared TRUE)
            endif()
        endif()
    endif()
    if(NOT (QUIREWISE_PDF_USE_FONT AND _qw_font_is_shared))
        add_executable(quirewise_pdf_type1_test tests/pdf_type1_test.c)
        target_compile_features(quirewise_pdf_type1_test PRIVATE c_std_11)
        target_include_directories(quirewise_pdf_type1_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(quirewise_pdf_type1_test PRIVATE Quirewise::Pdf)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT MSVC AND
           NOT QUIREWISE_BUILD_SHARED)
            # GNU ld wraps malloc/realloc inside the static library so the test can
            # inject allocation failures without a test hook in the library.
            target_link_options(quirewise_pdf_type1_test PRIVATE
                "-Wl,--wrap=malloc" "-Wl,--wrap=realloc")
            target_compile_definitions(quirewise_pdf_type1_test PRIVATE
                QW_PDF_TYPE1_TEST_WRAP_ALLOC=1)
        endif()
        add_test(NAME quirewise_pdf_type1_test COMMAND quirewise_pdf_type1_test)
    endif()

    add_executable(quirewise_pdf_layout_test tests/pdf_layout_test.c)
    target_compile_features(quirewise_pdf_layout_test PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_layout_test PRIVATE Quirewise::Pdf)
    add_test(NAME quirewise_pdf_layout COMMAND quirewise_pdf_layout_test)

    add_executable(quirewise_pdf_layout_negative_test
        tests/pdf_layout_negative_test.c)
    target_compile_features(quirewise_pdf_layout_negative_test PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_layout_negative_test PRIVATE Quirewise::Pdf)
    add_test(NAME quirewise_pdf_layout_negative
             COMMAND quirewise_pdf_layout_negative_test)

    # These five font suites exercise component-private parser/source/
    # selection entry points, not the public shared-library ABI. A shared
    # libquirewise_pdf intentionally exports only its public surface; keep
    # the white-box suites on static builds and exercise shared builds via
    # the public semantic/text/raster suites below.
    if(NOT QUIREWISE_BUILD_SHARED)
        add_executable(quirewise_pdf_font_test tests/pdf_font_test.c)
        target_compile_features(quirewise_pdf_font_test PRIVATE c_std_11)
        target_include_directories(quirewise_pdf_font_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(quirewise_pdf_font_test PRIVATE Quirewise::Pdf)
        target_compile_definitions(quirewise_pdf_font_test PRIVATE
            QW_PDF_FONT_ASSET="${CMAKE_CURRENT_SOURCE_DIR}/assets/font.ttf")
        add_test(NAME quirewise_pdf_font COMMAND quirewise_pdf_font_test)
    endif()

    # T05 font source provider: synthetic fixtures are generated at build time
    # (no third-party font data; see tests/tools/make_t05_fixtures.py).
    set(QW_PDF_T05_FIXTURE_DIR "${CMAKE_CURRENT_BINARY_DIR}/t05-fixtures")
    file(TO_CMAKE_PATH "${QW_PDF_T05_FIXTURE_DIR}" _qw_t05_fixture_dir)
    add_custom_command(
        OUTPUT "${QW_PDF_T05_FIXTURE_DIR}/fixtures-manifest.json"
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/make_t05_fixtures.py"
                "${QW_PDF_T05_FIXTURE_DIR}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/make_t05_fixtures.py"
        COMMENT "Generating T05 font-source fixtures"
        VERBATIM)
    add_custom_target(qw_pdf_t05_fixtures ALL
        DEPENDS "${QW_PDF_T05_FIXTURE_DIR}/fixtures-manifest.json")

    if(NOT QUIREWISE_BUILD_SHARED)
        add_executable(quirewise_pdf_font_source_test
            tests/pdf_font_source_test.c)
        target_compile_features(quirewise_pdf_font_source_test PRIVATE c_std_11)
        target_include_directories(quirewise_pdf_font_source_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(quirewise_pdf_font_source_test PRIVATE Quirewise::Pdf)
        target_compile_definitions(quirewise_pdf_font_source_test PRIVATE
            QW_PDF_T05_FIXTURE_DIR="${_qw_t05_fixture_dir}"
            QW_PDF_T05_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")
        add_dependencies(quirewise_pdf_font_source_test qw_pdf_t05_fixtures)
        add_test(NAME quirewise_pdf_font_source
                 COMMAND quirewise_pdf_font_source_test)
    endif()

    if(NOT QUIREWISE_BUILD_SHARED)
        add_executable(quirewise_pdf_font_source_negative_test
            tests/pdf_font_source_negative_test.c)
        target_compile_features(quirewise_pdf_font_source_negative_test
            PRIVATE c_std_11)
        target_include_directories(quirewise_pdf_font_source_negative_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(quirewise_pdf_font_source_negative_test
            PRIVATE Quirewise::Pdf)
        target_compile_definitions(quirewise_pdf_font_source_negative_test PRIVATE
            QW_PDF_T05_FIXTURE_DIR="${_qw_t05_fixture_dir}")
        add_dependencies(quirewise_pdf_font_source_negative_test
            qw_pdf_t05_fixtures)
        add_test(NAME quirewise_pdf_font_source_negative
                 COMMAND quirewise_pdf_font_source_negative_test)
    endif()

    # T06 standard-14/CJK selection: synthetic fonts and PDFs are generated at
    # build time (self-authored fixtures; see tests/tools/make_t06_fixtures.py).
    set(QW_PDF_T06_FIXTURE_DIR "${CMAKE_CURRENT_BINARY_DIR}/t06-fixtures")
    file(TO_CMAKE_PATH "${QW_PDF_T06_FIXTURE_DIR}" _qw_t06_fixture_dir)
    add_custom_command(
        OUTPUT "${QW_PDF_T06_FIXTURE_DIR}/fixtures-manifest.json"
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/make_t06_fixtures.py"
                "${QW_PDF_T06_FIXTURE_DIR}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/make_t06_fixtures.py"
        COMMENT "Generating T06 font-selection fixtures"
        VERBATIM)
    add_custom_target(qw_pdf_t06_fixtures ALL
        DEPENDS "${QW_PDF_T06_FIXTURE_DIR}/fixtures-manifest.json")

    if(NOT QUIREWISE_BUILD_SHARED)
        add_executable(quirewise_pdf_font_select_test
            tests/pdf_font_select_test.c)
        target_compile_features(quirewise_pdf_font_select_test PRIVATE c_std_11)
        target_include_directories(quirewise_pdf_font_select_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/font")
        target_link_libraries(quirewise_pdf_font_select_test PRIVATE Quirewise::Pdf)
        add_test(NAME quirewise_pdf_font_select
                 COMMAND quirewise_pdf_font_select_test)
    endif()

    if(NOT QUIREWISE_BUILD_SHARED)
        add_executable(quirewise_pdf_font_select_fixture_test
            tests/pdf_font_select_fixture_test.c)
        target_compile_features(quirewise_pdf_font_select_fixture_test
            PRIVATE c_std_11)
        target_include_directories(quirewise_pdf_font_select_fixture_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/font")
        target_link_libraries(quirewise_pdf_font_select_fixture_test
            PRIVATE Quirewise::Pdf)
        target_compile_definitions(quirewise_pdf_font_select_fixture_test PRIVATE
            QW_PDF_T06_FIXTURE_DIR="${_qw_t06_fixture_dir}"
            QW_PDF_T06_REPO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
        add_dependencies(quirewise_pdf_font_select_fixture_test
            qw_pdf_t06_fixtures)
        add_test(NAME quirewise_pdf_font_select_fixture
                 COMMAND quirewise_pdf_font_select_fixture_test)
    endif()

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

    if(NOT QUIREWISE_BUILD_SHARED)
        add_executable(quirewise_pdf_raw_stream_test tests/pdf_raw_stream_test.c)
        target_compile_features(quirewise_pdf_raw_stream_test PRIVATE c_std_11)
        target_link_libraries(quirewise_pdf_raw_stream_test PRIVATE Quirewise::Pdf)
        target_compile_definitions(quirewise_pdf_raw_stream_test PRIVATE
            QW_PDF_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
        add_test(NAME quirewise_pdf_raw_stream COMMAND quirewise_pdf_raw_stream_test)
    endif()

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
    target_link_libraries(quirewise_pdf_image_test PRIVATE
        Quirewise::Pdf Quirewise::Png)
    target_compile_definitions(quirewise_pdf_image_test PRIVATE
        QW_PDF_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    add_test(NAME quirewise_pdf_image COMMAND quirewise_pdf_image_test)

    # Raw stream/encoding/mapping white-box suites call component-private
    # qw_pdf_* helpers; like the font suites above they remain static tests.
    if(NOT QUIREWISE_BUILD_SHARED)
        add_executable(quirewise_pdf_encoding_test tests/pdf_encoding_test.c)
        target_compile_features(quirewise_pdf_encoding_test PRIVATE c_std_11)
        target_link_libraries(quirewise_pdf_encoding_test PRIVATE Quirewise::Pdf)
        add_test(NAME quirewise_pdf_encoding COMMAND quirewise_pdf_encoding_test)

        add_executable(quirewise_pdf_mapping_test tests/pdf_mapping_test.c)
        target_compile_features(quirewise_pdf_mapping_test PRIVATE c_std_11)
        target_link_libraries(quirewise_pdf_mapping_test PRIVATE Quirewise::Pdf)
        add_test(NAME quirewise_pdf_mapping COMMAND quirewise_pdf_mapping_test)

        add_executable(quirewise_pdf_mapping_fixture_test
            tests/pdf_mapping_fixture_test.c)
        target_compile_features(quirewise_pdf_mapping_fixture_test PRIVATE c_std_11)
        target_include_directories(quirewise_pdf_mapping_fixture_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(quirewise_pdf_mapping_fixture_test PRIVATE
            Quirewise::Pdf)
        target_compile_definitions(quirewise_pdf_mapping_fixture_test PRIVATE
            QW_PDF_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
            QW_PDF_MAPPING_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mapping")
        add_test(NAME quirewise_pdf_mapping_fixture
                 COMMAND quirewise_pdf_mapping_fixture_test)
    endif()

    # Layout/text/geometry white-box suites directly call private metric,
    # advance and layout extraction interfaces. Keep them on static builds.
    if(NOT QUIREWISE_BUILD_SHARED)
        add_executable(quirewise_pdf_horizontal_layout_test
            tests/pdf_horizontal_layout_test.c)
        target_compile_features(quirewise_pdf_horizontal_layout_test PRIVATE
            c_std_11)
        target_include_directories(quirewise_pdf_horizontal_layout_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(quirewise_pdf_horizontal_layout_test PRIVATE
            Quirewise::Pdf)
        target_compile_definitions(quirewise_pdf_horizontal_layout_test PRIVATE
            QW_T07_LAYOUT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/layout"
            QW_T07_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
        add_test(NAME quirewise_pdf_horizontal_layout
                 COMMAND quirewise_pdf_horizontal_layout_test)

        add_executable(quirewise_pdf_vertical_layout_test
            tests/pdf_vertical_layout_test.c)
        target_compile_features(quirewise_pdf_vertical_layout_test PRIVATE
            c_std_11)
        target_include_directories(quirewise_pdf_vertical_layout_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(quirewise_pdf_vertical_layout_test PRIVATE
            Quirewise::Pdf)
        target_compile_definitions(quirewise_pdf_vertical_layout_test PRIVATE
            QW_T09_VERTICAL_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/vertical")
        add_test(NAME quirewise_pdf_vertical_layout
                 COMMAND quirewise_pdf_vertical_layout_test)

        add_executable(quirewise_pdf_geometry_test tests/pdf_geometry_test.c)
        target_compile_features(quirewise_pdf_geometry_test PRIVATE c_std_11)
        target_include_directories(quirewise_pdf_geometry_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(quirewise_pdf_geometry_test PRIVATE Quirewise::Pdf)
        add_test(NAME quirewise_pdf_geometry
                 COMMAND quirewise_pdf_geometry_test)

        add_executable(quirewise_pdf_complex_text_test
            tests/pdf_complex_text_test.c)
        target_compile_features(quirewise_pdf_complex_text_test PRIVATE c_std_11)
        target_include_directories(quirewise_pdf_complex_text_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(quirewise_pdf_complex_text_test PRIVATE
            Quirewise::Pdf)
        target_compile_definitions(quirewise_pdf_complex_text_test PRIVATE
            QW_T10_COMPLEX_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/complex"
            QW_T10_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
        add_test(NAME quirewise_pdf_complex_text
                 COMMAND quirewise_pdf_complex_text_test)
        add_executable(quirewise_pdf_layout_extract_test
            tests/pdf_layout_extract_test.c)
        target_compile_features(quirewise_pdf_layout_extract_test PRIVATE
            c_std_11)
        target_include_directories(quirewise_pdf_layout_extract_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(quirewise_pdf_layout_extract_test PRIVATE
            Quirewise::Pdf)
        target_compile_definitions(quirewise_pdf_layout_extract_test PRIVATE
            QW_T11_EXTRACT_VERTICAL_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/vertical"
            QW_T11_EXTRACT_COMPLEX_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/complex"
            QW_T11_EXTRACT_LAYOUT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/layout"
            QW_T11_EXTRACT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
        add_test(NAME quirewise_pdf_layout_extract
                 COMMAND quirewise_pdf_layout_extract_test)
    endif()
    add_executable(quirewise_pdf_semantic_test tests/pdf_semantic_test.c)
    target_compile_features(quirewise_pdf_semantic_test PRIVATE c_std_11)
    target_include_directories(quirewise_pdf_semantic_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(quirewise_pdf_semantic_test PRIVATE Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_semantic_test PRIVATE
        QW_PDF_SEMANTIC_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/semantic"
        QW_PDF_SEMANTIC_SHARED_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    add_test(NAME quirewise_pdf_semantic
             COMMAND quirewise_pdf_semantic_test)

    add_executable(quirewise_pdf_reading_order_test
        tests/pdf_reading_order_test.c)
    target_compile_features(quirewise_pdf_reading_order_test PRIVATE
        c_std_11)
    target_link_libraries(quirewise_pdf_reading_order_test PRIVATE
        Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_reading_order_test PRIVATE
        QW_PDF_READING_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/reading")
    add_test(NAME quirewise_pdf_reading_order
             COMMAND quirewise_pdf_reading_order_test)

    add_executable(quirewise_pdf_page_analysis_test
        tests/pdf_page_analysis_test.c)
    target_compile_features(quirewise_pdf_page_analysis_test PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_page_analysis_test PRIVATE
        Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_page_analysis_test PRIVATE
        QW_T13_ANALYSIS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/analysis")
    add_test(NAME quirewise_pdf_page_analysis
             COMMAND quirewise_pdf_page_analysis_test)

    add_executable(quirewise_pdf_structure_test
        tests/pdf_page_structure_test.c)
    target_compile_features(quirewise_pdf_structure_test PRIVATE c_std_11)
    target_link_libraries(quirewise_pdf_structure_test PRIVATE
        Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_structure_test PRIVATE
        QW_T13_ANALYSIS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/analysis")
    add_test(NAME quirewise_pdf_page_analysis_structure
             COMMAND quirewise_pdf_structure_test)

    add_executable(quirewise_pdf_page_analysis_fastpath_test
        tests/pdf_page_analysis_fastpath_test.c)
    target_compile_features(quirewise_pdf_page_analysis_fastpath_test PRIVATE
        c_std_11)
    target_link_libraries(quirewise_pdf_page_analysis_fastpath_test PRIVATE
        Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_page_analysis_fastpath_test
        PRIVATE
        QW_T13_ANALYSIS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/analysis")
    add_test(NAME quirewise_pdf_page_analysis_fastpath
             COMMAND quirewise_pdf_page_analysis_fastpath_test)

    # Composition/lifecycle/image-decode white-box suites also call private
    # object/stream entry points (qw_pdf_open and below); keep them static.
    if(NOT QUIREWISE_BUILD_SHARED)
    add_executable(quirewise_pdf_compose_test tests/pdf_compose_test.c)
    target_compile_features(quirewise_pdf_compose_test PRIVATE c_std_11)
    target_include_directories(quirewise_pdf_compose_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(quirewise_pdf_compose_test PRIVATE Quirewise::Pdf)
    target_compile_definitions(quirewise_pdf_compose_test PRIVATE
        QW_PDF_COMPOSE_MINIMAL="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/minimal.pdf"
        QW_PDF_COMPOSE_XREFSTREAM="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/xrefstream.pdf"
        QW_PDF_COMPOSE_COMPRESSED="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/compressed.pdf"
        QW_PDF_COMPOSE_STRUCTURE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/with-structure.pdf"
        QW_PDF_COMPOSE_OUTLINES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/outlines-two-pages.pdf"
        QW_PDF_COMPOSE_NAMED_DESTS="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/outlines-named-dests.pdf"
        QW_PDF_COMPOSE_INLINE_DESTS="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/outlines-inline-dests.pdf"
        QW_PDF_COMPOSE_INLINE_NAMES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/outlines-inline-names.pdf"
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
endif()

if(QUIREWISE_BUILD_SHARED)
    if(WIN32)
        # Match the DLL name recorded in the import library (and the
        # unprefixed names of the SDK shared components).
        set_target_properties(quirewise_pdf PROPERTIES PREFIX "")
    endif()
    if(WIN32)
        set(_qw_pdf_exports
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/quirewise_pdf.def")
        set(_qw_pdf_export_extra "")
        if(QUIREWISE_PDF_BUILD_IR)
            string(APPEND _qw_pdf_export_extra
                "    qwir_pdf_register_dialect\n    qwir_pdf_write_snapshot\n")
        endif()
        if(QUIREWISE_PDF_BUILD_EDIT)
            string(APPEND _qw_pdf_export_extra
                "    qw_pdf_edit_can_redo\n"
                "    qw_pdf_edit_can_undo\n"
                "    qw_pdf_edit_close\n"
                "    qw_pdf_edit_delete_draw\n"
                "    qw_pdf_edit_draw_at\n"
                "    qw_pdf_edit_draw_count\n"
                "    qw_pdf_edit_find_draw\n"
                "    qw_pdf_edit_grayscale\n"
                "    qw_pdf_edit_history_info\n"
                "    qw_pdf_edit_open\n"
                "    qw_pdf_edit_open_project\n"
                "    qw_pdf_edit_page_count\n"
                "    qw_pdf_edit_page_draw_count\n"
                "    qw_pdf_edit_page_rotate\n"
                "    qw_pdf_edit_read_pixels\n"
                "    qw_pdf_edit_redo\n"
                "    qw_pdf_edit_replace_all_rgba8\n"
                "    qw_pdf_edit_replace_draw_image8\n"
                "    qw_pdf_edit_replace_draw_rgba8\n"
                "    qw_pdf_edit_replace_draw_rgba8_alpha\n"
                "    qw_pdf_edit_replace_draw_gray8_alpha\n"
                "    qw_pdf_edit_replace_draw_gray8_alpha_resized\n"
                "    qw_pdf_edit_rotate_draw\n"
                "    qw_pdf_edit_save_project\n"
                "    qw_pdf_edit_scan_apply\n"
                "    qw_pdf_edit_scan_apply_expanded\n"
                "    qw_pdf_edit_scan_apply_crop\n"
                "    qw_pdf_edit_scan_apply_dewarp\n"
                "    qw_pdf_edit_scan_apply_perspective\n"
                "    qw_pdf_edit_scan_detect\n"
                "    qw_pdf_edit_scan_detect_quad\n"
                "    qw_pdf_edit_scan_eligibility\n"
                "    qw_pdf_edit_scan_preview\n"
                "    qw_pdf_edit_scan_preview_crop\n"
                "    qw_pdf_edit_scan_preview_dewarp\n"
                "    qw_pdf_edit_scan_preview_expanded\n"
                "    qw_pdf_edit_scan_preview_perspective\n"
                "    qw_pdf_edit_scan_reframe_expanded\n"
                "    qw_pdf_edit_scan_preview_destroy\n"
                "    qw_pdf_edit_set_history_limit\n"
                "    qw_pdf_edit_text_font_map\n"
                "    qw_pdf_edit_text_locate\n"
                "    qw_pdf_edit_text_scope_map\n"
                "    qw_pdf_edit_text_snapshot\n"
                "    qw_pdf_edit_text_snapshot_info\n"
                "    qw_pdf_edit_text_snapshot_layout\n"
                "    qw_pdf_edit_text_snapshot_release\n"
                "    qw_pdf_edit_text_warning\n"
                "    qw_pdf_edit_text_warning_count\n"
                "    qw_pdf_edit_undo\n"
                "    qw_pdf_edit_write\n")
        endif()
        if(QUIREWISE_PDF_BUILD_PAGED)
            string(APPEND _qw_pdf_export_extra
                "    qw_pdf_paged_abi_version\n"
                "    qw_pdf_paged_attach_render\n"
                "    qw_pdf_paged_build\n"
                "    qw_pdf_paged_close\n"
                "    qw_pdf_paged_open_file\n"
                "    qw_pdf_paged_open_memory\n"
                "    qw_pdf_paged_page_count\n"
                "    qw_pdf_paged_page_destroy\n"
                "    qw_pdf_paged_page_fallback_reason\n"
                "    qw_pdf_paged_page_image\n"
                "    qw_pdf_paged_page_info\n"
                "    qw_pdf_paged_page_order\n"
                "    qw_pdf_paged_page_render\n"
                "    qw_pdf_paged_page_run\n"
                "    qw_pdf_paged_read_page\n"
                "    qw_pdf_paged_replace_image\n"
                "    qw_pdf_paged_save\n"
                "    qw_pdf_paged_stats\n")
        endif()
        if(NOT _qw_pdf_export_extra STREQUAL "")
            file(READ "${_qw_pdf_exports}" _qw_pdf_exports_text)
            string(APPEND _qw_pdf_exports_text "\n${_qw_pdf_export_extra}")
            set(_qw_pdf_exports
                "${CMAKE_CURRENT_BINARY_DIR}/quirewise_pdf_extra.def")
            file(WRITE "${_qw_pdf_exports}" "${_qw_pdf_exports_text}")
        endif()
        if(MSVC)
            target_link_options(quirewise_pdf PRIVATE
                "/DEF:${_qw_pdf_exports}")
        else()
            target_link_options(quirewise_pdf PRIVATE "${_qw_pdf_exports}")
        endif()
    else()
        set(_qw_pdf_exports
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/quirewise_pdf.map")
        set(_qw_pdf_export_lines "")
        if(QUIREWISE_PDF_BUILD_IR)
            string(APPEND _qw_pdf_export_lines
                "    qwir_pdf_register_dialect;\n"
                "    qwir_pdf_write_snapshot;\n")
        endif()
        if(QUIREWISE_PDF_BUILD_EDIT)
            string(APPEND _qw_pdf_export_lines
                "    qw_pdf_edit_can_redo;\n"
                "    qw_pdf_edit_can_undo;\n"
                "    qw_pdf_edit_close;\n"
                "    qw_pdf_edit_delete_draw;\n"
                "    qw_pdf_edit_draw_at;\n"
                "    qw_pdf_edit_draw_count;\n"
                "    qw_pdf_edit_find_draw;\n"
                "    qw_pdf_edit_grayscale;\n"
                "    qw_pdf_edit_history_info;\n"
                "    qw_pdf_edit_open;\n"
                "    qw_pdf_edit_open_project;\n"
                "    qw_pdf_edit_page_count;\n"
                "    qw_pdf_edit_page_draw_count;\n"
                "    qw_pdf_edit_page_rotate;\n"
                "    qw_pdf_edit_read_pixels;\n"
                "    qw_pdf_edit_redo;\n"
                "    qw_pdf_edit_replace_all_rgba8;\n"
                "    qw_pdf_edit_replace_draw_image8;\n"
                "    qw_pdf_edit_replace_draw_rgba8;\n"
                "    qw_pdf_edit_replace_draw_rgba8_alpha;\n"
                "    qw_pdf_edit_replace_draw_gray8_alpha;\n"
                "    qw_pdf_edit_replace_draw_gray8_alpha_resized;\n"
                "    qw_pdf_edit_rotate_draw;\n"
                "    qw_pdf_edit_save_project;\n"
                "    qw_pdf_edit_scan_apply;\n"
                "    qw_pdf_edit_scan_apply_expanded;\n"
                "    qw_pdf_edit_scan_apply_crop;\n"
                "    qw_pdf_edit_scan_apply_dewarp;\n"
                "    qw_pdf_edit_scan_apply_perspective;\n"
                "    qw_pdf_edit_scan_detect;\n"
                "    qw_pdf_edit_scan_detect_quad;\n"
                "    qw_pdf_edit_scan_eligibility;\n"
                "    qw_pdf_edit_scan_preview;\n"
                "    qw_pdf_edit_scan_preview_crop;\n"
                "    qw_pdf_edit_scan_preview_dewarp;\n"
                "    qw_pdf_edit_scan_preview_expanded;\n"
                "    qw_pdf_edit_scan_preview_perspective;\n"
                "    qw_pdf_edit_scan_reframe_expanded;\n"
                "    qw_pdf_edit_scan_preview_destroy;\n"
                "    qw_pdf_edit_set_history_limit;\n"
                "    qw_pdf_edit_text_font_map;\n"
                "    qw_pdf_edit_text_locate;\n"
                "    qw_pdf_edit_text_scope_map;\n"
                "    qw_pdf_edit_text_snapshot;\n"
                "    qw_pdf_edit_text_snapshot_info;\n"
                "    qw_pdf_edit_text_snapshot_layout;\n"
                "    qw_pdf_edit_text_snapshot_release;\n"
                "    qw_pdf_edit_text_warning;\n"
                "    qw_pdf_edit_text_warning_count;\n"
                "    qw_pdf_edit_undo;\n"
                "    qw_pdf_edit_write;\n")
        endif()
        if(QUIREWISE_PDF_BUILD_PAGED)
            string(APPEND _qw_pdf_export_lines
                "    qw_pdf_paged_abi_version;\n"
                "    qw_pdf_paged_attach_render;\n"
                "    qw_pdf_paged_build;\n"
                "    qw_pdf_paged_close;\n"
                "    qw_pdf_paged_open_file;\n"
                "    qw_pdf_paged_open_memory;\n"
                "    qw_pdf_paged_page_count;\n"
                "    qw_pdf_paged_page_destroy;\n"
                "    qw_pdf_paged_page_fallback_reason;\n"
                "    qw_pdf_paged_page_image;\n"
                "    qw_pdf_paged_page_info;\n"
                "    qw_pdf_paged_page_order;\n"
                "    qw_pdf_paged_page_render;\n"
                "    qw_pdf_paged_page_run;\n"
                "    qw_pdf_paged_read_page;\n"
                "    qw_pdf_paged_replace_image;\n"
                "    qw_pdf_paged_save;\n"
                "    qw_pdf_paged_stats;\n")
        endif()
        if(NOT _qw_pdf_export_lines STREQUAL "")
            file(READ "${_qw_pdf_exports}" _qw_pdf_exports_text)
            string(REPLACE "  local:"
                "${_qw_pdf_export_lines}  local:"
                _qw_pdf_exports_text "${_qw_pdf_exports_text}")
            set(_qw_pdf_exports
                "${CMAKE_CURRENT_BINARY_DIR}/quirewise_pdf_extra.map")
            file(WRITE "${_qw_pdf_exports}" "${_qw_pdf_exports_text}")
        endif()
        target_link_options(quirewise_pdf PRIVATE
            "-Wl,--version-script=${_qw_pdf_exports}")
    endif()
    set_property(TARGET quirewise_pdf APPEND PROPERTY
        LINK_DEPENDS "${_qw_pdf_exports}")
endif()
