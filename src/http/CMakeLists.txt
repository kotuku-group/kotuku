# HTTP Module

set (MOD http)
set (INC_MOD_HTTP TRUE PARENT_SCOPE)

# Use XXD to convert the auth.tiri script to a C binary file

if (XXD_CMD STREQUAL "XXD_CMD-NOTFOUND")
   if (WIN32)
      # Use PowerShell Format-Hex as fallback on Windows
      add_custom_command (OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/auth.c"
         COMMAND powershell -NoProfile -ExecutionPolicy Bypass -Command "$bytes = [System.IO.File]::ReadAllBytes('${CMAKE_CURRENT_SOURCE_DIR}/auth.tiri'); $output = \"unsigned char glAuthScript[] = {`n  \"; for($i=0; $i -lt $bytes.Length; $i++) { if($i % 20 -eq 0 -and $i -ne 0) { $output += \"`n  \" }; $output += '0x' + $bytes[$i].ToString('x2'); if($i -lt $bytes.Length-1) { $output += ',' } }; $output += \"`n};`nunsigned int glAuthScriptLength = $($bytes.Length);`n\"; [System.IO.File]::WriteAllText('${CMAKE_CURRENT_SOURCE_DIR}/auth.c', $output)"
         DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/auth.tiri"
         WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
         COMMENT "Generating C binary from auth.tiri using PowerShell"
         VERBATIM)

      add_custom_target (http_auth DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/auth.c")
      register_generated_header_target (http_auth)
   elseif (NOT (OD_CMD STREQUAL "OD_CMD-NOTFOUND"))
      # Linux/Unix fallback using od
      add_custom_command (OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/auth.c"
         COMMAND bash -c "{ printf 'unsigned char glAuthScript[] = {\\n'; od -An -tx1 -v '${CMAKE_CURRENT_SOURCE_DIR}/auth.tiri' | awk '{for(i=1;i<=NF;i++){if(NR>1||i>1)printf \", \"; if((((NR-1)*16+i-1)%20)==0 && (NR>1||i>1))printf \"\\n  \"; printf \"0x%s\",$i}} END{printf \"\\n};\\n\"}'; stat -c 'unsigned int glAuthScriptLength = %s;' '${CMAKE_CURRENT_SOURCE_DIR}/auth.tiri' 2>/dev/null || stat -f 'unsigned int glAuthScriptLength = %z;' '${CMAKE_CURRENT_SOURCE_DIR}/auth.tiri'; } > auth.c"
         DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/auth.tiri"
         WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
         COMMENT "Generating C binary from auth.tiri using od"
         VERBATIM)

      add_custom_target (http_auth DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/auth.c")
      register_generated_header_target (http_auth)
   else ()
      message (STATUS "The xxd command is unavailable on this system")
   endif ()
else ()
   add_custom_command (OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/auth.c"
      COMMAND bash -c "\"${XXD_CMD}\" -c20 -i \"${CMAKE_CURRENT_SOURCE_DIR}/auth.tiri\" | sed 's/.*_auth_tiri\\[\\]/unsigned char glAuthScript[]/g;s/.*_auth_tiri_len/unsigned int glAuthScriptLength/g;s/, /,/g;s/ *$$//' > auth.c"
      DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/auth.tiri"
      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
      COMMENT "Generating C binary from auth.tiri"
      VERBATIM)

   add_custom_target (http_auth DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/auth.c")
   register_generated_header_target (http_auth)
endif ()

idl_gen ("${MOD}.tdl" NAME ${MOD}_defs OUTPUT "${INCLUDE_OUTPUT}/modules/${MOD}.h" APPEND_IDL "${MOD}_def.c")

add_library (${MOD})
target_link_libraries (${MOD} PUBLIC base64)
set_module_defaults (${MOD} "Http")
target_sources (${MOD} PRIVATE "${MOD}.cpp" "auth.c")

flute_test (http "tests/test_http.tiri" LABELS suite_network)
flute_test (http_validate "tests/test_validate_header.tiri" LABELS suite_network)
flute_test (http_advanced "tests/test_advanced_features.tiri" LABELS suite_network)
flute_test (http_concurrent "tests/test_concurrent.tiri" LABELS suite_network)
flute_test (http_content_types "tests/test_content_types.tiri" LABELS suite_network)
flute_test (http_edge_cases "tests/test_edge_cases.tiri" LABELS suite_network)
flute_test (http_large "tests/test_large_requests.tiri" LABELS suite_network)
flute_test (http_methods "tests/test_methods.tiri" LABELS suite_network)
flute_test (http_responses "tests/test_response_features.tiri" LABELS suite_network)
flute_test (http_security "tests/test_security.tiri" LABELS suite_network)
flute_test (http_server_middleware "tests/test_server_middleware.tiri" LABELS suite_network)
flute_test (http_state_mgmnt "tests/test_state_management.tiri" LABELS suite_network)
flute_test (http_authentication "tests/test_authentication.tiri" LABELS suite_network)
flute_test (http_upgrade "tests/test_upgrade.tiri" LABELS suite_network)
flute_test (http_connection_lifecycle "tests/test_connection_lifecycle.tiri" LABELS suite_network)

if (UNIT_TESTS)
   target_compile_definitions(http PRIVATE UNIT_TESTS)

   # Standalone known-answer test for md5.c.  It is compiled with optimisation and strict aliasing in every build
   # type; these private options follow the inherited flags, including KOTUKU_NO_STRICT_ALIASING, and take precedence.

   add_executable (test_http_md5 "tests/test_md5.cpp")
   set_target_properties (test_http_md5 PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)

   if (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT MSVC)
      target_compile_options (test_http_md5 PRIVATE -O2 -fstrict-aliasing -Wstrict-aliasing=2)
   endif ()

   add_test (NAME http_md5 COMMAND test_http_md5)
   set_tests_properties (http_md5 PROPERTIES LABELS "http;suite_network" TIMEOUT 30)
endif ()
