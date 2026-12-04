# Filter module

set (MOD filter)
set (INC_MOD_FILTER TRUE PARENT_SCOPE)

idl_gen ("${MOD}.tdl" NAME ${MOD}_defs OUTPUT "${INCLUDE_OUTPUT}/modules/filter.h"
   DEPENDS "${PROJECT_SOURCE_DIR}/src/vector/vector_constants.tdl")

idl_compile ("${MOD}.tdl" NAME ${MOD}_idl OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/idl.h"
   DEPENDS "${PROJECT_SOURCE_DIR}/src/vector/vector_constants.tdl")

add_library (${MOD})

set_module_defaults (${MOD} "Flt")

if (MSVC)
   target_compile_options (${MOD} PRIVATE /GS- /MP)
else ()
   target_compile_options (${MOD} PRIVATE
     "$<${GCC_COMPAT}:$<BUILD_INTERFACE:-Wno-narrowing;-Wno-uninitialized>>")
endif ()

set (filter_sources
   "${CMAKE_CURRENT_SOURCE_DIR}/filter_module.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/filter.cpp")

target_sources (${MOD} PRIVATE ${filter_sources})

target_include_directories (${MOD} PRIVATE
   "${PROJECT_SOURCE_DIR}/src/vector"
   "${PROJECT_SOURCE_DIR}/src/vector/agg/include")

# vector.h has no include guard and the filter sources do not include it, so it is always the precompiled header.

target_precompile_headers (${MOD} PRIVATE
   "${PROJECT_SOURCE_DIR}/src/vector/vector.h" "filter.h")

target_link_libraries (${MOD} PRIVATE vector_common linear_rgb unicode ${MATH_LINK})

# Use the Vector jump table while retaining the private class layouts from vector.h.
target_compile_definitions (${MOD} PRIVATE KOTUKU_VECTOR_CLIENT)

add_dependencies (${MOD} vector)

if (UNIT_TESTS)
   target_compile_definitions (${MOD} PRIVATE UNIT_TESTS)
   flute_test(filter_unit_tests "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_unit_tests.tiri")
endif ()

flute_test(filter_bounds "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_bounds.tiri")
flute_test(filter_channel "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_channel.tiri")
flute_test(filter_cellular "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_cellular.tiri")
flute_test(filter_turbulence "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_turbulence.tiri")
flute_test(filter_numeric "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_numeric.tiri")
flute_test(filter_parameters "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_parameters.tiri")
flute_test(filter_lookup "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_lookup.tiri")
flute_test(filter_refraction "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_refraction.tiri")
flute_test(filter_edge "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_edge.tiri")
flute_test(filter_percentile "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_percentile.tiri")
flute_test(filter_source_height "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_source_height.tiri")
flute_test(filter_symmetry "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_symmetry.tiri")
flute_test(filter_tile "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_tile.tiri")
flute_test(filter_scatter "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_scatter.tiri")
flute_test(filter_flow "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_flow.tiri")
flute_test(filter_weave "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_weave.tiri")
flute_test(filter_paving "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_paving.tiri")
flute_test(filter_gradientmap "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_gradientmap.tiri")
flute_test(filter_math "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_math.tiri")
flute_test(filter_colour_space "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_colour_space.tiri")
flute_test(filter_lighting "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_lighting.tiri")
flute_test(filter_pipeline "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_pipeline.tiri")
