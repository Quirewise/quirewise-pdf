# Optional PDF scan test targets (included from CMakeLists.txt inside the
# QUIREWISE_PDF_BUILD_SCAN branch).
            add_executable(quirewise_pdf_edit_scan_rgb_test
                tests/pdf_edit_scan_rgb_test.c)
            target_compile_features(quirewise_pdf_edit_scan_rgb_test PRIVATE c_std_11)
            target_link_libraries(quirewise_pdf_edit_scan_rgb_test
                PRIVATE Quirewise::PdfEdit)
            target_compile_definitions(quirewise_pdf_edit_scan_rgb_test PRIVATE
                QW_PDF_EDIT_SCAN_RGB_SKEW="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-skew-rgb.pdf")
            add_test(NAME quirewise_pdf_edit_scan_rgb
                COMMAND quirewise_pdf_edit_scan_rgb_test)

            add_executable(quirewise_pdf_edit_scan_codec_color_test
                tests/pdf_edit_scan_codec_color_test.c)
            target_compile_features(quirewise_pdf_edit_scan_codec_color_test PRIVATE c_std_11)
            target_link_libraries(quirewise_pdf_edit_scan_codec_color_test
                PRIVATE Quirewise::PdfEdit)
            target_compile_definitions(quirewise_pdf_edit_scan_codec_color_test PRIVATE
                QW_SCAN_DCT_GRAY="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-skew-dct-gray.pdf"
                QW_SCAN_DCT_RGB="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-skew-dct-rgb.pdf"
                QW_SCAN_REJECT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit")
            add_test(NAME quirewise_pdf_edit_scan_codec_color
                COMMAND quirewise_pdf_edit_scan_codec_color_test)

            add_executable(quirewise_pdf_edit_scan_geom_test
                tests/pdf_edit_scan_geom_test.c)
            target_compile_features(quirewise_pdf_edit_scan_geom_test PRIVATE c_std_11)
            target_link_libraries(quirewise_pdf_edit_scan_geom_test PRIVATE Quirewise::PdfEdit)
            target_compile_definitions(quirewise_pdf_edit_scan_geom_test PRIVATE
                QW_SCAN_GEOM_QUAD_GRAY="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-quad-gray.pdf"
                QW_SCAN_GEOM_QUAD_RGB="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-quad-rgb.pdf"
                QW_SCAN_GEOM_DEWARP_GRAY="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-dewarp-gray.pdf"
                QW_SCAN_GEOM_DEWARP_RGB="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-dewarp-rgb.pdf"
                QW_SCAN_GEOM_SKEW_GRAY="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-skew-gray.pdf"
                QW_SCAN_GEOM_SKEW_RGB="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-skew-rgb.pdf"
                QW_SCAN_GEOM_RGB_GRAY="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/rgb-and-gray.pdf")
            add_test(NAME quirewise_pdf_edit_scan_geom
                COMMAND quirewise_pdf_edit_scan_geom_test)

            add_executable(quirewise_pdf_edit_scan_lowbit_test
                tests/pdf_edit_scan_lowbit_test.c)
            target_compile_features(quirewise_pdf_edit_scan_lowbit_test PRIVATE c_std_11)
            target_link_libraries(quirewise_pdf_edit_scan_lowbit_test
                PRIVATE Quirewise::PdfEdit)
            target_compile_definitions(quirewise_pdf_edit_scan_lowbit_test PRIVATE
                QW_SCAN_LOWBIT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit"
                QW_SCAN_LOWBIT_ORIG="${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/data/scan-lowbit-gray.orig.raw")
            add_test(NAME quirewise_pdf_edit_scan_lowbit
                COMMAND quirewise_pdf_edit_scan_lowbit_test)

            add_executable(quirewise_pdf_edit_scan_exif_test
                tests/pdf_edit_scan_exif_test.c)
            target_compile_features(quirewise_pdf_edit_scan_exif_test PRIVATE c_std_11)
            target_link_libraries(quirewise_pdf_edit_scan_exif_test
                PRIVATE Quirewise::PdfEdit)
            target_compile_definitions(quirewise_pdf_edit_scan_exif_test PRIVATE
                QW_SCAN_EXIF_GRAY="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-exif-gray.pdf"
                QW_SCAN_EXIF_REF="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit/scan-skew-dct-gray.pdf")
            add_test(NAME quirewise_pdf_edit_scan_exif
                COMMAND quirewise_pdf_edit_scan_exif_test)

            add_executable(quirewise_pdf_edit_scan_ccitt_test
                tests/pdf_edit_scan_ccitt_test.c)
            target_compile_features(quirewise_pdf_edit_scan_ccitt_test PRIVATE c_std_11)
            target_link_libraries(quirewise_pdf_edit_scan_ccitt_test
                PRIVATE Quirewise::PdfEdit)
            target_compile_definitions(quirewise_pdf_edit_scan_ccitt_test PRIVATE
                QW_CCITT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit"
                QW_CCITT_ORIG="${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/data/scan-lowbit-gray.orig.raw")
            add_test(NAME quirewise_pdf_edit_scan_ccitt
                COMMAND quirewise_pdf_edit_scan_ccitt_test)

            add_executable(quirewise_pdf_edit_scan_indexed_test
                tests/pdf_edit_scan_indexed_test.c)
            target_compile_features(quirewise_pdf_edit_scan_indexed_test PRIVATE c_std_11)
            target_link_libraries(quirewise_pdf_edit_scan_indexed_test
                PRIVATE Quirewise::PdfEdit)
            target_compile_definitions(quirewise_pdf_edit_scan_indexed_test PRIVATE
                QW_INDEXED_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/edit"
                QW_INDEXED_ORIG="${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/data/scan-lowbit-gray.orig.raw")
            add_test(NAME quirewise_pdf_edit_scan_indexed
                COMMAND quirewise_pdf_edit_scan_indexed_test)
