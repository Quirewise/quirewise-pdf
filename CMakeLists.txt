cmake_minimum_required(VERSION 3.21)
project(QuirewisePdf VERSION 0.8.0 LANGUAGES C)

option(QUIREWISE_BUILD_SHARED "Build Quirewise libraries as shared libraries" OFF)

if(QUIREWISE_BUILD_SHARED)
    set(QW_LIBRARY_TYPE SHARED)
else()
    set(QW_LIBRARY_TYPE STATIC)
endif()

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)

if(NOT TARGET Quirewise::Base)
    if(QUIREWISE_BASE_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_BASE_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quirewise-base")
    else()
        find_package(QuirewiseBase CONFIG REQUIRED)
    endif()
endif()
if(NOT TARGET Quirewise::Core)
    if(QUIREWISE_CORE_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_CORE_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quirewise-core")
    else()
        find_package(QuirewiseCore CONFIG REQUIRED)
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
    src/pdf_encoding.c
    src/pdf_crypt.c
    src/pdf_provider.c
    src/pdf_write.c
    src/pdf_compose.c
    src/font/pdf_font.c
    src/font/pdf_cff.c)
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
    PRIVATE $<BUILD_INTERFACE:Quirewise::Base>)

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
    target_link_libraries(quirewise_pdf_ccitt_test PRIVATE Quirewise::Pdf Quirewise::Base)
    add_test(NAME quirewise_pdf_ccitt COMMAND quirewise_pdf_ccitt_test)
    add_executable(quirewise_pdf_jbig2_test tests/pdf_jbig2_test.c)
    target_compile_features(quirewise_pdf_jbig2_test PRIVATE c_std_11)
    target_include_directories(quirewise_pdf_jbig2_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(quirewise_pdf_jbig2_test PRIVATE Quirewise::Pdf Quirewise::Base)
    target_compile_definitions(quirewise_pdf_jbig2_test PRIVATE
        QW_PDF_JBIG2_SYMBOL="${CMAKE_CURRENT_SOURCE_DIR}/../quirewise-base/tests/data/jbig2/symbol-dict.jb2"
        QW_PDF_JBIG2_SYMBOL_PBM="${CMAKE_CURRENT_SOURCE_DIR}/../quirewise-base/tests/data/jbig2/symbol-dict.pbm"
        QW_PDF_JBIG2_BENCH="${CMAKE_CURRENT_SOURCE_DIR}/../quirewise-base/tests/data/jbig2/bench-baseline.jb2")
    add_test(NAME quirewise_pdf_jbig2 COMMAND quirewise_pdf_jbig2_test)
endif()

if(QUIREWISE_BUILD_SHARED AND WIN32)
    set_target_properties(quirewise_pdf PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
endif()

