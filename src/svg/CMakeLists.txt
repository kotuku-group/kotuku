# SVG module

set (MOD svg)
set (INC_MOD_SVG TRUE PARENT_SCOPE)

idl_gen ("${MOD}.tdl" NAME ${MOD}_defs
   OUTPUT "${INCLUDE_OUTPUT}/modules/${MOD}.h")

idl_compile ("${MOD}.tdl" NAME ${MOD}_idl OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/${MOD}_def.c")

# The animation lookup tables are generated from animation.xml and the class and module documentation.  The output is
# checked in, so only the build_headers stamp is tracked for cleaning.

if (KOTUKU_DEFS_AVAILABLE)
   set (ANIM_GEN_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/gen_animation.tiri")
   set (ANIM_GEN_STAMP "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/svg_anim_gen.stamp")
   file (GLOB ANIM_GEN_CLASS_DOCS CONFIGURE_DEPENDS
      "${PROJECT_SOURCE_DIR}/docs/xml/modules/classes/vector*.xml"
      "${PROJECT_SOURCE_DIR}/docs/xml/modules/classes/gradient*.xml"
      "${PROJECT_SOURCE_DIR}/docs/xml/modules/classes/filtereffect.xml"
      "${PROJECT_SOURCE_DIR}/docs/xml/modules/classes/*fx.xml")

   add_custom_command (OUTPUT "${ANIM_GEN_STAMP}"
      COMMAND ${ORIGO_CMD} "${ANIM_GEN_SCRIPT}" "--log-warning" "sdk=${PROJECT_SOURCE_DIR}"
         "src=${CMAKE_CURRENT_SOURCE_DIR}/animation.xml"
         "output-header=${CMAKE_CURRENT_SOURCE_DIR}/anim_generated.h"
         "output-source=${CMAKE_CURRENT_SOURCE_DIR}/anim_generated.cpp"
      COMMAND ${CMAKE_COMMAND} -E touch "${ANIM_GEN_STAMP}"
      WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
      DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/animation.xml" "${ANIM_GEN_SCRIPT}"
         "${PROJECT_SOURCE_DIR}/docs/xml/modules/core.xml"
         "${PROJECT_SOURCE_DIR}/docs/xml/modules/vector.xml" "${PROJECT_SOURCE_DIR}/docs/xml/modules/filter.xml"
         ${ANIM_GEN_CLASS_DOCS}
      COMMENT "Generating SVG animation tables from animation.xml"
      VERBATIM)

   add_custom_target (svg_anim_gen DEPENDS "${ANIM_GEN_STAMP}")
   register_generated_header_target (svg_anim_gen)
   # The header presets also run with BUILD_DEFS disabled. Order metadata generation in those builds too.
   cmake_language (DEFER DIRECTORY "${PROJECT_SOURCE_DIR}" CALL add_dependencies svg_anim_gen core_defs vector_defs)
   if (NOT DISABLE_FILTERS)
      cmake_language (DEFER DIRECTORY "${PROJECT_SOURCE_DIR}" CALL add_dependencies svg_anim_gen filter_defs)
   endif ()
endif ()

add_library (${MOD})

set_module_defaults (${MOD} "Svg")

if (MSVC)
   # For Katana
   target_compile_definitions (${MOD} PRIVATE "YY_NO_UNISTD_H")

   # svg.cpp is an amalgamation unit that exceeds the standard COFF section limit in Debug builds.
   target_compile_options (${MOD} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/bigobj>")
endif ()

target_sources (${MOD} PRIVATE
   "${CMAKE_CURRENT_SOURCE_DIR}/${MOD}.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/svg_render.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/katana-parser/src/foundation.c"
   "${CMAKE_CURRENT_SOURCE_DIR}/katana-parser/src/katana.lex.c"
   "${CMAKE_CURRENT_SOURCE_DIR}/katana-parser/src/katana.tab.c"
   "${CMAKE_CURRENT_SOURCE_DIR}/katana-parser/src/parser.c"
   "${CMAKE_CURRENT_SOURCE_DIR}/katana-parser/src/selector.c"
   "${CMAKE_CURRENT_SOURCE_DIR}/katana-parser/src/tokenizer.c")

target_include_directories (${MOD} PRIVATE
   "${PROJECT_SOURCE_DIR}/src/vector/agg/include"
   "${CMAKE_CURRENT_SOURCE_DIR}/katana-parser/src")

target_link_libraries (${MOD} PUBLIC linear_rgb)
target_link_libraries (${MOD} PUBLIC base64 unicode)
target_link_libraries (${MOD} PRIVATE diffusion_subdivision)

target_link_libraries (${MOD} PRIVATE ${MATH_LINK})

flute_test (svg_output "tests/test_svg.tiri" NO_HOST_FONTS LABELS suite_graphics suite_xml)
flute_test (svg_meshgradient_roundtrip "tests/test_meshgradient_roundtrip.tiri" LABELS suite_graphics)
flute_test (svg_diffusiongradient_roundtrip "tests/test_diffusiongradient_roundtrip.tiri" LABELS suite_graphics)
flute_test (svg_defs_export "tests/test_defs_export.tiri" LABELS suite_graphics)
flute_test (svg_units "tests/test_units.tiri" LABELS suite_graphics)
flute_test (svg_text_positioning "tests/test_text_positioning.tiri" LABELS suite_graphics)
flute_test (svg_pattern_aspect_ratio "tests/test_pattern_aspect_ratio.tiri" LABELS suite_graphics)
flute_test (svg_xvg_xquery "tests/test_xvg_xquery.tiri" LABELS suite_graphics suite_xml)
flute_test (svg_xvg_data_query "tests/test_xvg_data_query.tiri" LABELS suite_graphics suite_xml)
flute_test (svg_params "tests/test_svg_params.tiri" LABELS suite_graphics)
flute_test (svg_params_schema "tests/test_svg_param_schema.tiri" LABELS suite_graphics)
flute_test (svg_maps "tests/test_svg_maps.tiri" LABELS suite_graphics)
flute_test (svg_filter_primitives "tests/test_filter_primitives.tiri" LABELS suite_graphics)
flute_test (svg_filter_lighting_xml "tests/test_filter_lighting_xml.tiri" LABELS suite_graphics)
flute_test (svg_filter_sources "tests/test_filter_sources.tiri" LABELS suite_graphics)
flute_test (svg_animation "tests/test_animation.tiri" LABELS suite_graphics)
flute_test (svg_compositing "tests/test_compositing.tiri" LABELS suite_graphics)
flute_test (svg_errors "tests/test_svg_errors.tiri" LABELS suite_graphics)
flute_test (svg_target_lifetime "tests/test_target_lifetime.tiri" LABELS suite_graphics)

# Manually run tests.  svg_anim_generator reads the XML documentation and animation.xml from the source tree, so its
# results depend on the state of that tree rather than on the installed build.
# flute_test (svg_anim_generator "tests/test_anim_generator.tiri")
# flute_test (svg_roundtrip "tests/test_roundtrip.tiri")
