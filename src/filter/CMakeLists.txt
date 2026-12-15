# Filter module

set (MOD filter)
set (INC_MOD_FILTER TRUE PARENT_SCOPE)

idl_gen ("${MOD}.tdl" NAME ${MOD}_defs OUTPUT "${INCLUDE_OUTPUT}/modules/filter.h"
   DEPENDS "${PROJECT_SOURCE_DIR}/src/vector/vector_constants.tdl")

idl_compile ("${MOD}.tdl" NAME ${MOD}_idl OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/include/idl.h"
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
   "${CMAKE_CURRENT_SOURCE_DIR}/filter.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/filter_render_utils.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/filter_xml.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/filter_links.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/filter_operations.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/filter_params.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/filter_plan.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/filter_geometry.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/filter_surfaces.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/filter_cache.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/filter_curve_eval.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/filter_inputs.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/filter_regions.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/pptbf.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_class.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_effect.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_curve.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_blur.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_gabor.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_cellular.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_cellstructure.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_contour.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_channel.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_grade.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_colourmatrix.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_composite.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_convolve.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_custom.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_displacement.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_edge.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_feedback.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_flood.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_flow.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_gradientmap.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_halftone.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_image.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_isoline.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_lighting.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_lookup.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_math.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_merge.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_morphology.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_motionblur.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_slopeblur.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_transform.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_paving.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_percentile.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_radialblur.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_refraction.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_remap.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_scatter.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_source.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_symmetry.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_tile.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_turbulence.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_weave.cpp")

if (UNIT_TESTS)
   list (APPEND filter_sources
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_cellular.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_periodic_lattice.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_contour.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_marching_squares.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_derivatives.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_gabor.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_grade.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_math.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_sampling.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_composite.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_halftone.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_lighting.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_motionblur.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_slopeblur.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_percentile.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_radialblur.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_resample.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_feedback.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_symmetry.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_weave.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_cache.cpp")
endif ()

target_sources (${MOD} PRIVATE ${filter_sources})

target_include_directories (${MOD} PRIVATE
   "${CMAKE_CURRENT_SOURCE_DIR}/include"
   "${PROJECT_SOURCE_DIR}/src/vector"
   "${PROJECT_SOURCE_DIR}/src/vector/agg/include")

# vector.h has no include guard and the filter sources do not include it, so it is always the precompiled header.

target_precompile_headers (${MOD} PRIVATE
   "${PROJECT_SOURCE_DIR}/src/vector/vector.h" "include/filter.h")

target_link_libraries (${MOD} PRIVATE vector_common linear_rgb unicode ${MATH_LINK})

# Use the Vector jump table while retaining the private class layouts from vector.h.
target_compile_definitions (${MOD} PRIVATE KOTUKU_VECTOR_CLIENT)

if (UNIT_TESTS)
   target_compile_definitions (${MOD} PRIVATE UNIT_TESTS)
   if (MSVC)
      # The shared CHECK macro uses C++20 __VA_OPT__.
      target_compile_options (${MOD} PRIVATE /Zc:preprocessor)
   endif ()
   flute_test(filter_unit_tests "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_unit_tests.tiri" LABELS suite_graphics)
endif ()

flute_test(filter_bounds "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_bounds.tiri" LABELS suite_graphics)
flute_test(filter_channel "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_channel.tiri" LABELS suite_graphics)
flute_test(filter_grade "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_grade.tiri" LABELS suite_graphics)
flute_test(filter_gabor "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_gabor.tiri" LABELS suite_graphics)
flute_test(filter_cellular "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_cellular.tiri" LABELS suite_graphics)
flute_test(filter_cellstructure "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_cellstructure.tiri" LABELS suite_graphics)
flute_test(filter_contour "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_contour.tiri" LABELS suite_graphics)
flute_test(filter_extract_paths "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_extract_paths.tiri" LABELS suite_graphics)
flute_test(filter_turbulence "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_turbulence.tiri" LABELS suite_graphics)
flute_test(filter_numeric "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_numeric.tiri" LABELS suite_graphics)
flute_test(filter_parameters "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_parameters.tiri" LABELS suite_graphics)
flute_test(filter_lookup "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_lookup.tiri" LABELS suite_graphics)
flute_test(filter_curve "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_curve.tiri" LABELS suite_graphics)
flute_test(filter_refraction "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_refraction.tiri" LABELS suite_graphics)
flute_test(filter_edge "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_edge.tiri" LABELS suite_graphics)
flute_test(filter_percentile "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_percentile.tiri" LABELS suite_graphics)
flute_test(filter_motionblur "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_motionblur.tiri" LABELS suite_graphics)
flute_test(filter_slopeblur "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_slopeblur.tiri" LABELS suite_graphics)
flute_test(filter_radialblur "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_radialblur.tiri" LABELS suite_graphics)
flute_test(filter_source_height "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_source_height.tiri" LABELS suite_graphics)
flute_test(filter_symmetry "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_symmetry.tiri" LABELS suite_graphics)
flute_test(filter_tile "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_tile.tiri" LABELS suite_graphics)
flute_test(filter_transform "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_transform.tiri" LABELS suite_graphics)
flute_test(filter_scatter "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_scatter.tiri" LABELS suite_graphics)
flute_test(filter_flow "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_flow.tiri" LABELS suite_graphics)
flute_test(filter_weave "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_weave.tiri" LABELS suite_graphics)
flute_test(filter_paving "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_paving.tiri" LABELS suite_graphics)
flute_test(filter_gradientmap "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_gradientmap.tiri" LABELS suite_graphics)
flute_test(filter_halftone "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_halftone.tiri" LABELS suite_graphics)
flute_test(filter_math "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_math.tiri" LABELS suite_graphics)
flute_test(filter_colour_space "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_colour_space.tiri" LABELS suite_graphics)
flute_test(filter_composite "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_composite.tiri" LABELS suite_graphics)
flute_test(filter_lighting "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_lighting.tiri" LABELS suite_graphics)

option (KOTUKU_LIGHTING_MEMORY_TESTS "Run high-resolution lighting memory tests" OFF)
if (BUILD_TESTS AND KOTUKU_LIGHTING_MEMORY_TESTS)
   flute_test(filter_lighting_memory "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_lighting_memory.tiri"
      LABELS suite_graphics)
   set_tests_properties(filter_lighting_memory PROPERTIES WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
endif ()

flute_test(filter_pipeline "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_pipeline.tiri" LABELS suite_graphics)
flute_test(filter_offscene "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_offscene.tiri" LABELS suite_graphics)
flute_test(filter_feedback "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_feedback.tiri" LABELS suite_graphics)
flute_test(filter_isoline "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_isoline.tiri" LABELS suite_graphics)
flute_test(filter_resolution "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_resolution.tiri" LABELS suite_graphics)
if (UNIT_TESTS)
   flute_test(filter_cache "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_cache.tiri" LABELS suite_graphics)
endif ()
