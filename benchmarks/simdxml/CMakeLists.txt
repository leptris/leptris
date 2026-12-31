# simdxml-lane benchmark driver (perf: beat simdxml).
#
# bench_simdxml compares leptris parse/query paths against pugixml and
# libxml2 on the simdxml-published shapes (see gen_shapes.py / README.md).
# pugixml and libxml2 are optional; the leptris rows always build.

leptris_add_benchmark(bench_simdxml CXX bench_simdxml.cpp)

if(PUGIXML_AVAILABLE)
    target_compile_definitions(bench_simdxml PRIVATE HAVE_PUGIXML=1)
    if(PUGIXML_TARGET)
        target_link_libraries(bench_simdxml PRIVATE ${PUGIXML_TARGET})
    else()
        target_include_directories(bench_simdxml PRIVATE ${PUGIXML_INCLUDE_DIR})
        target_link_libraries(bench_simdxml PRIVATE ${PUGIXML_LIBRARY})
    endif()
endif()

if(LIBXML2_AVAILABLE)
    target_compile_definitions(bench_simdxml PRIVATE HAVE_LIBXML2=1)
    target_include_directories(bench_simdxml PRIVATE ${LIBXML2_INCLUDE_DIR})
    target_link_libraries(bench_simdxml PRIVATE ${LIBXML2_LIBRARY})
endif()
