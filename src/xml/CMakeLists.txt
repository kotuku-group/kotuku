# XML Module

set (MOD xml)
set (INC_MOD_XML TRUE PARENT_SCOPE)

idl_gen ("${MOD}.tdl"
   NAME ${MOD}_defs
   OUTPUT "${INCLUDE_OUTPUT}/modules/${MOD}.h"
   ARGS  "output-defs=${MOD}_def.c" "output-proto=${MOD}_def.c"
   DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${MOD}.cpp"
   APPEND_IDL "${MOD}_def.c")

add_library (${MOD})
target_link_libraries (${MOD} PUBLIC unicode)
set_module_defaults (${MOD} "Xml")

# Unescape Library

add_library (xml_unescape OBJECT "${CMAKE_CURRENT_SOURCE_DIR}/unescape.cpp")
target_include_directories (xml_unescape PRIVATE "${PROJECT_SOURCE_DIR}/include")
set_target_properties (xml_unescape PROPERTIES CXX_STANDARD 20 POSITION_INDEPENDENT_CODE ON)

# Schema Support Library

add_library (xml_schema OBJECT
   "${CMAKE_CURRENT_SOURCE_DIR}/schema/schema_types.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/schema/schema_parser.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/schema/type_checker.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/xpath_value.cpp")

target_include_directories (xml_schema PRIVATE "${PROJECT_SOURCE_DIR}/include")
set_target_properties (xml_schema PROPERTIES CXX_STANDARD 20 POSITION_INDEPENDENT_CODE ON)

add_generated_header_dependencies (xml_schema core_defs xml_defs xquery_defs)
add_generated_header_dependencies (xml_unescape core_defs xml_defs xquery_defs)

target_compile_definitions (${MOD} PRIVATE "PRV_XML_MODULE" "PRV_XML")
target_compile_definitions (xml_schema PRIVATE "PRV_XML_MODULE" "PRV_XML")
target_compile_definitions (xml_unescape PRIVATE "PRV_XML_MODULE" "PRV_XML")

# Module Code

target_sources (${MOD} PRIVATE
   "${CMAKE_CURRENT_SOURCE_DIR}/${MOD}.cpp"
   $<TARGET_OBJECTS:xml_unescape>
   $<TARGET_OBJECTS:xml_schema>)

# Tests

flute_test (${MOD}_basic "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_basic.tiri" LABELS suite_xml)
flute_test (${MOD}_advanced "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_advanced_features.tiri" LABELS suite_xml)
flute_test (${MOD}_data_sources "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_data_sources.tiri" LABELS suite_xml)
flute_test (${MOD}_error_handling "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_error_handling.tiri" LABELS suite_xml)
flute_test (${MOD}_manipulation "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_xml_manipulation.tiri" LABELS suite_xml)
flute_test (${MOD}_parsing "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_xml_parsing.tiri" LABELS suite_xml)
flute_test (${MOD}_namespaces "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_namespaces.tiri" LABELS suite_xml)
flute_test (${MOD}_variables "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_xquery_variables.tiri" LABELS suite_xml)
flute_test (${MOD}_schema_validation "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_schema_validation.tiri" LABELS suite_xml)
flute_test (${MOD}_simd_scanning "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_simd_scanning.tiri" LABELS suite_xml)
