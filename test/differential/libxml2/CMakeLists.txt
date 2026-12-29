# libxml2-oracle differential harness (#2537).
#
# Built only when LEPTRIS_BUILD_LIBXML2_DIFF=ON (and BUILD_TESTING=ON).
# The harness links libxml2 alongside libleptris and compares strict
# parse verdicts, recover-mode tree shape, XPath 1.0 results and C14N
# output over a deterministic seed corpus plus seeded mutations.

find_package(LibXml2 QUIET)
if(LIBXML2_FOUND)
    set(LEPTRIS_DIFF_LIBXML2_TARGET LibXml2::LibXml2)
else()
    find_path(LEPTRIS_DIFF_LIBXML2_INCLUDE_DIR NAMES libxml/parser.h
              PATH_SUFFIXES libxml2)
    find_library(LEPTRIS_DIFF_LIBXML2_LIBRARY NAMES xml2)
    if(NOT LEPTRIS_DIFF_LIBXML2_INCLUDE_DIR OR
       NOT LEPTRIS_DIFF_LIBXML2_LIBRARY)
        message(FATAL_ERROR
            "LEPTRIS_BUILD_LIBXML2_DIFF=ON but libxml2 was not found")
    endif()
endif()

add_executable(leptris_diff_libxml2 diff_libxml2.cpp)
target_include_directories(leptris_diff_libxml2 PRIVATE
    ${PROJECT_SOURCE_DIR}/src/include)
target_compile_features(leptris_diff_libxml2 PRIVATE cxx_std_11)
if(TARGET leptris_static)
    target_link_libraries(leptris_diff_libxml2 PRIVATE leptris_static)
else()
    target_link_libraries(leptris_diff_libxml2 PRIVATE leptris_objects)
endif()
if(LEPTRIS_DIFF_LIBXML2_TARGET)
    target_link_libraries(leptris_diff_libxml2
        PRIVATE LibXml2::LibXml2)
else()
    target_include_directories(leptris_diff_libxml2 PRIVATE
        ${LEPTRIS_DIFF_LIBXML2_INCLUDE_DIR})
    target_link_libraries(leptris_diff_libxml2
        PRIVATE ${LEPTRIS_DIFF_LIBXML2_LIBRARY})
endif()
target_compile_definitions(leptris_diff_libxml2 PRIVATE
    LEPTRIS_DIFF_LIBXML2_DEFAULT_CORPUS="${CMAKE_CURRENT_SOURCE_DIR}/corpus"
    LEPTRIS_DIFF_LIBXML2_DEFAULT_DISPOSITIONS="${CMAKE_CURRENT_SOURCE_DIR}/dispositions.tsv")

# Deterministic PR lane: bundled seed corpus + fixed-seed mutations.
add_test(NAME diff_libxml2_seed
    COMMAND leptris_diff_libxml2 --seed 1 --mutants 4)
set_tests_properties(diff_libxml2_seed PROPERTIES
    TIMEOUT 300
    LABELS "differential;libxml2")
