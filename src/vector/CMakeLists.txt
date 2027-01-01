# Vector module

set (MOD vector)
set (INC_MOD_VECTOR TRUE PARENT_SCOPE)

set (vector_tdl_dependencies
   "${CMAKE_CURRENT_SOURCE_DIR}/colour_modes.tdl"
   "${CMAKE_CURRENT_SOURCE_DIR}/vector_constants.tdl"
   "${CMAKE_CURRENT_SOURCE_DIR}/vectorgradient.tdl")

idl_gen ("${MOD}.tdl" NAME ${MOD}_defs OUTPUT "${INCLUDE_OUTPUT}/modules/vector.h"
   ARGS "output-defs=module_def.c"
   DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/vector_functions.cpp" ${vector_tdl_dependencies})

idl_compile ("${MOD}.tdl" NAME ${MOD}_idl OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/idl.h"
   DEPENDS ${vector_tdl_dependencies})

# Vector and Filter share affine transforms, curve flattening, dashing and stroking for AGG path iteration, as well as
# aspect ratio support, colour maps, colour ramps and the pixel format.  Keep these implementations independent of
# Vector module globals.  The static archive supplies one copy to a static build and a local copy to each modular library.

add_library (vector_common STATIC)

set_target_properties (vector_common PROPERTIES
   CXX_STANDARD 20
   CXX_STANDARD_REQUIRED ON
   POSITION_INDEPENDENT_CODE ON)

target_sources (vector_common PRIVATE
   "${CMAKE_CURRENT_SOURCE_DIR}/colour_adjustment.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/aspect_ratio.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/colourmaps.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/pixfmt.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/painters/gradient_colours.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/agg/src/agg_curves.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/agg/src/agg_trans_affine.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/agg/src/agg_vcgen_dash.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/agg/src/agg_vcgen_stroke.cpp")

target_include_directories (vector_common PRIVATE
   "${PROJECT_SOURCE_DIR}/include"
   "${CMAKE_CURRENT_SOURCE_DIR}/agg/include")

# Batch vector_common into a single unity TU to avoid generating a separate precompiled header.
set_target_properties (vector_common PROPERTIES UNITY_BUILD ON)

if (MSVC)
   target_compile_options (vector_common PRIVATE /GS-)
else ()
   target_compile_options (vector_common PRIVATE
     "$<${GCC_COMPAT}:$<BUILD_INTERFACE:-Wno-narrowing;-Wno-uninitialized>>")
endif ()

# glLinearRGB (linear_rgb) and CoreBase are resolved by the module that links vector_common.

if (UNIT_TESTS)
   target_compile_definitions (vector_common PRIVATE UNIT_TESTS) # Keeps the vector.h layout identical to the modules
endif ()

# SVG and the subdivision tests only need the header-only colour transfers, without AGG or module globals.
add_library (diffusion_subdivision STATIC "painters/gradient_diffusion_subdivision.cpp")
set_target_properties (diffusion_subdivision PROPERTIES
   CXX_STANDARD 20
   CXX_STANDARD_REQUIRED ON
   POSITION_INDEPENDENT_CODE ON)
target_include_directories (diffusion_subdivision PRIVATE "${PROJECT_SOURCE_DIR}/include" "${PROJECT_BINARY_DIR}")
add_generated_header_dependencies (diffusion_subdivision display_defs image_defs vector_defs)

add_library (${MOD})

set_module_defaults (${MOD} "Vec")

if (MSVC)
   target_compile_options (${MOD} PRIVATE /GS- /MP)
else ()
target_compile_options (${MOD} PRIVATE
  "$<${GCC_COMPAT}:$<BUILD_INTERFACE:-Wno-narrowing;-Wno-uninitialized>>")
endif ()

#add_definitions ("-DDBG_DRAW=1")

set (vector_sources
   "${CMAKE_CURRENT_SOURCE_DIR}/vector.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/vector_functions.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/vector_collection.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/kerning.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/mark_positioning.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/gsub.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/text_shaping.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/font.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/font_style.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/font_def.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/scene/scene.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/scene/lighting.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/painters/painters.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/transformers/transition.cpp")

set (vector_agg_sources
   "${CMAKE_CURRENT_SOURCE_DIR}/agg/src/agg_bezier_arc.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/agg/src/agg_vcgen_contour.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/agg/src/agg_vcgen_smooth_poly1.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/agg/src/agg_image_filters.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/agg/src/agg_line_aa_basics.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/agg/src/agg_line_profile_aa.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/agg/src/agg_trans_single_path.cpp")

target_sources (${MOD} PRIVATE
   ${vector_sources}
   ${vector_agg_sources})

target_include_directories (${MOD} PRIVATE
   "${CMAKE_CURRENT_SOURCE_DIR}/agg/include")

# Pre-compiling the main header speeds up compilation and eliminates the need to include it in source files.

kotuku_module_headers (${MOD} KOTUKU_PCH
   "vector.h" "font.h")

# Batch the AGG sources and keep module implementations separate for incremental builds.
set_source_files_properties(${vector_sources} PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
set_target_properties (${MOD} PROPERTIES UNITY_BUILD ON)

target_link_libraries (${MOD} PUBLIC unicode)
target_link_libraries (${MOD} PUBLIC linear_rgb)
target_link_libraries (${MOD} PRIVATE vector_common)
target_link_libraries (${MOD} PRIVATE ${MATH_LINK})
target_link_libraries (${MOD} PRIVATE freetype)

if (UNIT_TESTS)
   add_executable (vector_diffusion_subdivision_unit "tests/unit_diffusion_subdivision.cpp")
   target_link_libraries (vector_diffusion_subdivision_unit PRIVATE diffusion_subdivision)
   set_target_properties (vector_diffusion_subdivision_unit PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
   target_include_directories (vector_diffusion_subdivision_unit PRIVATE
      "${PROJECT_SOURCE_DIR}/include" "${PROJECT_BINARY_DIR}")
   add_test (NAME vector_diffusion_subdivision_unit COMMAND vector_diffusion_subdivision_unit)
   set_tests_properties (vector_diffusion_subdivision_unit PROPERTIES
      LABELS "vector;vector_diffusion_subdivision_unit;suite_graphics")
endif ()

flute_test(vector_readpainter "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_readpainter.tiri" LABELS suite_graphics)
flute_test(vector_fill_layers "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_fill_layers.tiri" LABELS suite_graphics)
flute_test(vector_paint_order "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_paint_order.tiri" LABELS suite_graphics)
flute_test(vector_parse_transform "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_parse_transform.tiri" LABELS suite_graphics)
flute_test(vector_push "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_push.tiri" LABELS suite_graphics)
flute_test(vector_apply_path "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_apply_path.tiri" LABELS suite_graphics)
flute_test(vector_clip_mask_cache "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_clip_mask_cache.tiri" LABELS suite_graphics)
flute_test(vector_gouraud_gradient "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_gouraud_gradient.tiri" LABELS suite_graphics)
flute_test(vector_mesh_gradient "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_mesh_gradient.tiri" LABELS suite_graphics)
flute_test(vector_diffusion_gradient "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_diffusion_gradient.tiri" LABELS suite_graphics)
flute_test(vector_conic_gradient "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_conic_gradient.tiri" LABELS suite_graphics)
flute_test(vector_contour_gradient "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_contour_gradient.tiri" LABELS suite_graphics)
flute_test(vector_gradient_easing_gamma "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_gradient_easing_gamma.tiri" LABELS suite_graphics)
flute_test(vector_gradient_colour_transform
   "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_gradient_colour_transform.tiri" LABELS suite_graphics)
flute_test(vector_gradient_transform "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_gradient_transform.tiri" LABELS suite_graphics)
flute_test(vector_distal_gradient "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_distal_gradient.tiri" LABELS suite_graphics)
flute_test(vector_isolated_bitmap_pool "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_isolated_bitmap_pool.tiri" LABELS suite_graphics)
flute_test(vector_shared_invalidation "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_shared_invalidation.tiri" LABELS suite_graphics)
flute_test(vector_pattern_aspect_ratio "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pattern_aspect_ratio.tiri" LABELS suite_graphics)
flute_test(vector_spread_reflect "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_spread_reflect.tiri" LABELS suite_graphics)
flute_test(vector_pattern_scale "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pattern_scale.tiri" LABELS suite_graphics)
flute_test(vector_viewport_pattern "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_viewport_pattern.tiri" LABELS suite_graphics)
flute_test(vector_callback_lifetimes "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_callback_lifetimes.tiri" LABELS suite_graphics)
flute_test(vector_lighting "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_vector_lighting.tiri" LABELS suite_graphics)
flute_test(vector_viewport_input_free "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_viewport_input_free.tiri" LABELS suite_graphics)
if (UNIT_TESTS)
   target_compile_definitions (${MOD} PRIVATE UNIT_TESTS)
   flute_test(vector_unit_tests "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_vector_unit_tests.tiri" LABELS suite_graphics)
   flute_test(vector_input_reentrancy "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_input_reentrancy.tiri" LABELS suite_graphics)
endif ()
flute_test(vector_focus "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_focus.tiri" LABELS suite_graphics)
flute_test(vector_buffered_viewport "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_buffered_viewport.tiri" LABELS suite_graphics)
flute_test(vector_visibility "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_visibility.tiri" LABELS suite_graphics)
flute_test(vector_path_command_spans "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_path_command_spans.tiri" LABELS suite_graphics)
flute_test(vector_dash_array "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_dash_array.tiri" LABELS suite_graphics)
flute_test(vector_text_path_length "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_text_path_length.tiri" LABELS suite_graphics)
flute_test(vector_text_font_size "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_text_font_size.tiri" LABELS suite_graphics)
flute_test(vector_text_wrap "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_text_wrap.tiri" LABELS suite_graphics)
flute_test(vector_text_positioning "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_text_positioning.tiri" LABELS suite_graphics)

flute_test(vector_drag_drop "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_drag_drop.tiri" LABELS suite_graphics)
