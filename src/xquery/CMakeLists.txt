# XQuery Module

# Enable unit tests for deep testing of non-release builds only.
if (NOT DEFINED UNIT_TESTS)
#   set (UNIT_TESTS ON)
endif ()

set (MOD xquery)
set (INC_MOD_XQUERY TRUE PARENT_SCOPE)

idl_gen ("${MOD}.tdl"
   NAME ${MOD}_defs
   OUTPUT "${INCLUDE_OUTPUT}/modules/${MOD}.h"
   ARGS  "output-defs=xquery_def.cpp" "output-proto=xquery_def.cpp"
   APPEND_IDL "${MOD}_def.cpp")

add_library (${MOD})
target_link_libraries (${MOD} PUBLIC base64 unicode)
set_module_defaults (${MOD} "Xq")

# XQuery Support Library

add_library (${MOD}_lib OBJECT
   "${CMAKE_CURRENT_SOURCE_DIR}/${MOD}.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/eval/eval_common.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/eval/eval_navigation.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/eval/eval_context.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/eval/eval_predicates.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/eval/eval_values.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/eval/eval_expression.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/eval/eval_flwor.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/eval/date_time_utils.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/eval/eval.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/api/xquery_functions.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/api/xquery_axis.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/api/xquery_prolog.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/functions/accessor_support.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/functions/func_accessors.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/functions/func_arrays.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/functions/func_booleans.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/functions/func_datetimes.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/functions/func_diagnostics.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/functions/func_documents.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/functions/func_maps.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/functions/func_math.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/functions/func_nodeset.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/functions/func_numbers.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/functions/func_qnames.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/functions/func_regex.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/functions/func_sequences.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/functions/func_strings.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/functions/function_library.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/parse/xquery_parser.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/parse/xquery_tokeniser.cpp")

target_include_directories (${MOD}_lib PRIVATE "${PROJECT_SOURCE_DIR}/include")
set_target_properties (${MOD}_lib PROPERTIES CXX_STANDARD 20 POSITION_INDEPENDENT_CODE ON)
target_compile_definitions (${MOD}_lib PRIVATE "PRV_XML" "PRV_XQUERY_MODULE")
add_generated_header_dependencies (${MOD}_lib core_defs xml_defs xquery_defs regex_defs)

# Enable precompiled headers for the xquery functions object library
# This must be done before the module target to avoid circular dependencies

kotuku_module_headers (${MOD}_lib KOTUKU_SMALL_TARGET_PCH
   # Heavy STL headers used across most files
   <string>
   <string_view>
   <vector>
   <memory>
   <optional>
   <format>
   <utility>
   <unordered_map>
   <unordered_set>
   <algorithm>
   # Kotuku headers
   <kotuku/main.h>
   <kotuku/modules/xml.h>
   <kotuku/modules/xquery.h>
   <kotuku/strings.hpp>
   # Third-party dependency
   <ankerl/unordered_dense.h>
   # Core internal headers
   "${CMAKE_CURRENT_SOURCE_DIR}/../xml/xml.h"
   "${CMAKE_CURRENT_SOURCE_DIR}/xquery.h")

# Enable unity builds to speed up compilation of the xquery functions library

if (NOT DEFINED CMAKE_UNITY_BUILD)
   set_target_properties(${MOD}_lib PROPERTIES UNITY_BUILD ON)
endif ()
set_target_properties(${MOD}_lib PROPERTIES UNITY_BUILD_BATCH_SIZE 8)

# Module Code

target_sources (${MOD} PRIVATE
   $<TARGET_OBJECTS:${MOD}_lib>
   $<TARGET_OBJECTS:xml_unescape>
   $<TARGET_OBJECTS:xml_schema>)

if (UNIT_TESTS)
   target_compile_definitions(${MOD}_lib PRIVATE "UNIT_TESTS")
endif ()

# Tests

foreach (TEST_NAME
   reserved_words func_ext sequences string_uri duration datetime edge_cases qname sandbox prolog_and_docs
   documents accessor constructors maps_arrays prolog core predicates axes advanced advanced_paths flwor
   module_loading type_expr type_constructors sequence_cardinality math qt_maps_arrays)
   flute_test (${MOD}_${TEST_NAME} "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_${TEST_NAME}.tiri" LABELS xquery suite_xml)
endforeach ()

file (GLOB QT3_TEST_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/qt/test_*.tiri")
list (SORT QT3_TEST_FILES)
foreach (QT3_TEST_FILE IN LISTS QT3_TEST_FILES)
   get_filename_component (QT3_TEST_STEM "${QT3_TEST_FILE}" NAME_WE)
   string (REGEX REPLACE "^test_" "" QT3_TEST_NAME "${QT3_TEST_STEM}")
   flute_test (${MOD}_qt_${QT3_TEST_NAME} "${QT3_TEST_FILE}" LABELS qt3 xquery)
endforeach ()

if (UNIT_TESTS)
   flute_test (${MOD}_unit_tests "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_unit_tests.tiri" LABELS xquery suite_xml)
endif ()
