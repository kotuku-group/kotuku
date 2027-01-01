# Filter module

set (MOD filter)
set (INC_MOD_FILTER TRUE PARENT_SCOPE)

idl_gen ("${MOD}.tdl" NAME ${MOD}_defs OUTPUT "${INCLUDE_OUTPUT}/modules/filter.h"
   DEPENDS "${PROJECT_SOURCE_DIR}/src/vector/vector_constants.tdl"
           "${PROJECT_SOURCE_DIR}/src/vector/colour_modes.tdl")

idl_compile ("${MOD}.tdl" NAME ${MOD}_idl OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/include/idl.h"
   DEPENDS "${PROJECT_SOURCE_DIR}/src/vector/vector_constants.tdl"
           "${PROJECT_SOURCE_DIR}/src/vector/colour_modes.tdl")

add_library (${MOD})

set_module_defaults (${MOD} "Flt")

option (KOTUKU_PPTBF_FLOAT_GABOR "Use single-precision Gabor kernels in CellStructureFX (changes rounding)" ON)
target_compile_definitions (${MOD} PRIVATE
   "$<$<BOOL:${KOTUKU_PPTBF_FLOAT_GABOR}>:KOTUKU_PPTBF_FLOAT_GABOR>")

if (MSVC)
   target_compile_options (${MOD} PRIVATE /GS- /MP /bigobj)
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
   "${CMAKE_CURRENT_SOURCE_DIR}/math_expr.cpp"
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
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_diffusion.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_channel.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_grade.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/classes/filter_tonemap.cpp"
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
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_diffusion.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_marching_squares.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_derivatives.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_gabor.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_grade.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_tonemap.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_math.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_merge.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_sampling.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_composite.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_halftone.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_lighting.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_motionblur.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_slopeblur.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_percentile.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_radialblur.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_hdr.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_resample.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_feedback.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_symmetry.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_weave.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_cache.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit_filter_pptbf.cpp")
endif ()

target_sources (${MOD} PRIVATE ${filter_sources})

if (KOTUKU_UNITY_BUILD)
   # Keep the module infrastructure and large lighting implementation separate.  Batch classes and tests
   # independently so enabling tests never changes a production batch.
   set_target_properties (${MOD} PROPERTIES UNITY_BUILD ON UNITY_BUILD_MODE GROUP)
   # Generated maEvaluate tables and anonymous test helpers collide within a translation unit.
   set_source_files_properties (classes/filter_curve.cpp tests/unit_filter_motionblur.cpp
      tests/unit_filter_slopeblur.cpp tests/unit_filter_radialblur.cpp tests/unit_filter_resample.cpp
      PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
   foreach (group classes tests)
      set (index 0)
      foreach (source IN LISTS filter_sources)
         if (source MATCHES "/${group}/" AND NOT source MATCHES "/filter_lighting.cpp$")
            math (EXPR batch "${index} / 6")
            set_source_files_properties ("${source}" PROPERTIES UNITY_GROUP "${group}_${batch}")
            math (EXPR index "${index} + 1")
         endif ()
      endforeach ()
   endforeach ()
endif ()

target_include_directories (${MOD} PRIVATE
   "${CMAKE_CURRENT_SOURCE_DIR}/include"
   "${PROJECT_SOURCE_DIR}/src/vector"
   "${PROJECT_SOURCE_DIR}/src/vector/agg/include")

# The filter sources expect the private vector and filter layouts before any other includes.

kotuku_module_headers (${MOD} KOTUKU_PCH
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

# Spread the expensive renders across CTest's per-test time budgets.

if (BUILD_TESTS)
   flute_test(filter_material "tests/test_filter_material.tiri" LABELS suite_graphics)
   set (FILTER_VISUAL_SHARDS 12)
   foreach (shard RANGE 1 ${FILTER_VISUAL_SHARDS})
      flute_test(filter_visual_${shard} "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter.tiri"
         LABELS suite_graphics filter_visual)
      set_tests_properties(filter_visual_${shard} PROPERTIES
         ENVIRONMENT "KOTUKU_FILTER_SHARD=${shard}/${FILTER_VISUAL_SHARDS}")
   endforeach ()
endif ()

flute_test(filter_extract_paths "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_extract_paths.tiri" LABELS suite_graphics)

option (KOTUKU_LIGHTING_MEMORY_TESTS "Run high-resolution lighting memory tests" OFF)
if (BUILD_TESTS AND KOTUKU_LIGHTING_MEMORY_TESTS)
   flute_test(filter_lighting_memory "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_lighting_memory.tiri"
      LABELS suite_graphics)
   set_tests_properties(filter_lighting_memory PROPERTIES WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
   flute_test(filter_hdr_benchmark "tests/test_filter_hdr_benchmark.tiri" LABELS suite_graphics)
endif ()

flute_test(filter_pipeline "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_pipeline.tiri" LABELS suite_graphics)
flute_test(filter_lookup "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_lookup.tiri" LABELS suite_graphics)
flute_test(filter_offscene "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_offscene.tiri" LABELS suite_graphics)
flute_test(filter_feedback "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_feedback.tiri" LABELS suite_graphics)
flute_test(filter_curve "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_curve.tiri" LABELS suite_graphics)
flute_test(filter_effects "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_effects.tiri" LABELS suite_graphics)
if (UNIT_TESTS)
   flute_test(filter_cache "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_cache.tiri" LABELS suite_graphics)
   flute_test(filter_scene_lighting "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_filter_scene_lighting.tiri"
      LABELS suite_graphics)
endif ()
