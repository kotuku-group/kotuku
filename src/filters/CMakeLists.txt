# Filters module
#
# Implements VectorFilter, FilterEffect and the effect classes.  The module exports no functions.  It is built on the
# Vector module's private headers, and the interface tables in ../vector/vector.h carry calls between the modules.

set (MOD filters)
set (INC_MOD_FILTERS TRUE PARENT_SCOPE)

idl_gen ("${MOD}.tdl" NAME ${MOD}_defs OUTPUT "${INCLUDE_OUTPUT}/modules/filters.h"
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

set (filters_sources
   "${CMAKE_CURRENT_SOURCE_DIR}/filters.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/filter.cpp")

target_sources (${MOD} PRIVATE ${filters_sources})

target_include_directories (${MOD} PRIVATE
   "${PROJECT_SOURCE_DIR}/src/vector"
   "${PROJECT_SOURCE_DIR}/src/vector/agg/include")

# vector.h has no include guard and the filter sources do not include it, so it is always the precompiled header.

target_precompile_headers (${MOD} PRIVATE
   "${PROJECT_SOURCE_DIR}/src/vector/vector.h" "filters.h")

target_link_libraries (${MOD} PRIVATE vector_common linear_rgb unicode ${MATH_LINK})

# The precompiled vector.h must have the same layout as in the Vector module, so the compile definitions match.

if (UNIT_TESTS)
   target_compile_definitions (${MOD} PRIVATE UNIT_TESTS)
endif ()

add_dependencies (${MOD} vector)

flute_test(filters_bounds "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_bounds.tiri")
flute_test(filters_cellular "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_cellular.tiri")
flute_test(filters_turbulence "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_turbulence.tiri")
#flute_test(filters_paving "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_paving.tiri")
#flute_test(filters_gradientmap "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_gradientmap.tiri")
#flute_test(filters_math "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_math.tiri")
#flute_test(filters_colour_space "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_colour_space.tiri")
#flute_test(filters_lighting "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_lighting.tiri")
#flute_test(filters_pipeline "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_pipeline.tiri")
