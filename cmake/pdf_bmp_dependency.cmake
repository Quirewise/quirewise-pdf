# BMP images are decoded by the standalone quirewise-bmp package; the PDF
# writer uses its strict compatibility profile. Source-tree builds take
# QUIREWISE_BMP_SOURCE_DIR; installed builds resolve QuirewiseBmp through
# find_package. Kept here so the package CMakeLists stays within the 1500-line
# layout limit.
if(NOT TARGET Quirewise::Bmp)
    if(QUIREWISE_BMP_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_BMP_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quirewise-bmp")
    else()
        find_package(QuirewiseBmp CONFIG REQUIRED)
    endif()
endif()
