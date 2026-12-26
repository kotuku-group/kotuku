# Document module

set (MOD "document")
set (INC_MOD_DOCUMENT TRUE PARENT_SCOPE)

idl_gen ("defs/${MOD}.tdl" NAME ${MOD}_defs OUTPUT "${INCLUDE_OUTPUT}/modules/${MOD}.h" APPEND_IDL "defs/module_def.c"
   ARGS "output-defs=defs/module_def.c" "output-proto=defs/module_def.c" "prototypes=static")

idl_gen ("defs/hashes.tdl" NAME ${MOD}_hashes OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/defs/hashes.h")

add_library (${MOD})
target_link_libraries (${MOD} PUBLIC unicode)
set_module_defaults (${MOD} "Doc")
target_sources (${MOD} PRIVATE "${MOD}.cpp")

# Enable precompiled headers for the document module to speed up compilation
kotuku_module_headers (${MOD} KOTUKU_SMALL_TARGET_PCH
   <kotuku/main.h>
   <kotuku/modules/xml.h>
   <kotuku/modules/document.h>
   <kotuku/modules/font.h>
   <kotuku/modules/display.h>
   <kotuku/modules/svg.h>
   <array>
   <variant>
   <stack>
   <cmath>
   <mutex>
   <charconv>)

flute_test (doc_layout "tests/test_layout.tiri" LABELS suite_graphics suite_xml)
flute_test (doc_benchmark "tests/test_benchmark.tiri" LABELS suite_graphics suite_xml)
flute_test (doc_stream "tests/test_stream.tiri" LABELS suite_graphics suite_xml)
flute_test (doc_roundtrip "tests/test_roundtrip.tiri" LABELS suite_graphics suite_xml)
flute_test (doc_xquery "tests/test_xquery.tiri" LABELS suite_graphics suite_xml)
