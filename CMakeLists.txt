# Kotuku Core Build File
#
# Release Config:  cmake -S . -B build/release -DCMAKE_BUILD_TYPE=Release
# Debug Config:    cmake -S . -B build/debug -DCMAKE_BUILD_TYPE=Debug -DCMAKE_INSTALL_PREFIX=local -DRUN_ANYWHERE=TRUE -DLINKED_PACKAGES=ON
# Fast Config:     cmake -S . -B build/fast -DCMAKE_BUILD_TYPE=FastBuild -DCMAKE_INSTALL_PREFIX=local -DRUN_ANYWHERE=TRUE
#                  (FastBuild optimises for compilation speed rather than runtime performance - uses -O0, faster linkers, minimal debug info)
# Git Release:     cmake -S . -B build/release-git -DCMAKE_BUILD_TYPE=Release -DINSTALL_EXAMPLES=TRUE -DCMAKE_INSTALL_PREFIX=kotuku-linux64-$(date +'%Y%m%d') -DRUN_ANYWHERE=TRUE -DBUILD_TESTS=OFF
#
# A build can target a local folder by adding -DCMAKE_INSTALL_PREFIX=local -DRUN_ANYWHERE=TRUE
#
# Build:   cmake --build build/release --parallel -- -O
# Install: sudo cmake --install build/release
# Test:    ctest --testdir build/release -C Release --output-on-failure
#
# A static build can be enabled with -DKOTUKU_STATIC=ON if the intention is to embed Kotuku into another project.
# This may be useful if you intend to use a limited feature-set, like the vector graphics API.  Static builds
# should be customised with an isolated output folder that is exclusive to the target project.  Sharing a static
# build across multiple projects can otherwise lead to confusing outcomes.
#
# Windows release packages can be created using CPack integration:
#
#   cmake -S . -B release -DCMAKE_BUILD_TYPE=Release -DINSTALL_EXAMPLES=ON -DENABLE_CPACK=ON
#   cmake --build release --config Release
#   cmake --install release
#   cd release && cpack -G ZIP
#   cmake --build . --target package_sfx  # Creates Self-Extracting EXE (requires 7-Zip)
#
# Requirements:
#   - 7-Zip installed for SFX generation (optional, auto-detected)
#   - NSIS for installer generation (optional, auto-detected)

cmake_minimum_required(VERSION 3.28)

set (CMAKE_COLOR_DIAGNOSTICS ON)
set (CMAKE_MSVC_DEBUG_INFORMATION_FORMAT
   "$<$<CONFIG:Debug,RelWithDebInfo,FastBuild>:Embedded>")

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
   message (STATUS "CMAKE_BUILD_TYPE not set, defaulting to Release")
   set (CMAKE_BUILD_TYPE "Release" CACHE STRING "Build type" FORCE)
endif ()

add_compile_definitions($<$<CONFIG:Release>:KOTUKU_RELEASE_BUILD>)

include (CheckIncludeFiles)
include (CheckTypeSize)
include (CheckFunctionExists)
include (CheckSymbolExists)
include (CheckCSourceCompiles)
include (CheckIncludeFileCXX)
include (CheckStructHasMember)
include (CheckLibraryExists)
include (TestBigEndian)
include (ExternalProject)

file(READ "${CMAKE_SOURCE_DIR}/pkg/version.txt" KOTUKU_VERSION_STRING)
string(STRIP "${KOTUKU_VERSION_STRING}" KOTUKU_VERSION_STRING)

project (Kotuku VERSION ${KOTUKU_VERSION_STRING} LANGUAGES C CXX)

if (PROJECT_IS_TOP_LEVEL)
   option (BUILD_TESTING "Enable test registration" ON)
   if (BUILD_TESTING)
      enable_testing ()
   endif ()
else ()
   set (BUILD_TESTING OFF)
endif ()

include (CMakeDependentOption)

set (TIRI_LANGUAGE_VERSION "1.0")

if (NOT TIRI_LANGUAGE_VERSION MATCHES "^(0|[1-9][0-9]*)(\\.(0|[1-9][0-9]*))*$")
   message (FATAL_ERROR "Invalid canonical Tiri language version: ${TIRI_LANGUAGE_VERSION}")
endif ()

if (NOT KOTUKU_VERSION_STRING MATCHES "^(0|[1-9][0-9]*)(\\.(0|[1-9][0-9]*))*$")
   message (FATAL_ERROR "Invalid canonical Kotuku runtime version: ${KOTUKU_VERSION_STRING}")
endif ()

configure_file ("${PROJECT_SOURCE_DIR}/src/tiri/runtime_versions.h.in"
   "${CMAKE_BINARY_DIR}/runtime_versions.h" @ONLY)

if(POLICY CMP0177)
   cmake_policy(SET CMP0177 NEW) # Normalise install destination paths (converts slashes etc)
endif()

# To switch on a custom option use -D, e.g. -DKOTUKU_VLOG=ON

option (KOTUKU_UNITY_BUILD "Batch Filter and Scintilla sources for faster builds" ON)
option (KOTUKU_PCH "Precompile common C++ headers" ON)
option (KOTUKU_SMALL_TARGET_PCH "Precompile headers for Document and XQuery" OFF)

# Some modules rely on CMake to include their common headers before any source code.  Preserve that
# include order even when skipping precompilation, using one wrapper for compilers such as GCC and MSVC.
function (kotuku_module_headers Target EnablePCH)
   if (KOTUKU_PCH AND ${EnablePCH} AND NOT CMAKE_DISABLE_PRECOMPILE_HEADERS)
      target_precompile_headers (${Target} PRIVATE ${ARGN})
      return ()
   endif ()

   set (HEADER_CONTENT "")
   foreach (HEADER IN LISTS ARGN)
      if (NOT HEADER MATCHES "^<")
         cmake_path (ABSOLUTE_PATH HEADER NORMALIZE)
         set (HEADER "\"${HEADER}\"")
      endif ()
      string (APPEND HEADER_CONTENT "#include ${HEADER}\n")
   endforeach ()
   set (WRAPPER "${CMAKE_CURRENT_BINARY_DIR}/${Target}_includes.h")
   file (CONFIGURE OUTPUT "${WRAPPER}" CONTENT "${HEADER_CONTENT}" @ONLY)
   if (MSVC)
      target_compile_options (${Target} PRIVATE "/FI${WRAPPER}")
   else ()
      target_compile_options (${Target} PRIVATE -include "${WRAPPER}")
   endif ()
endfunction ()

option (KOTUKU_STATIC            "Build as a set of static libraries instead of the default modular build." OFF)
option (KOTUKU_STATIC_OPENSSL    "Statically link OpenSSL libraries instead of using system shared libraries" OFF)
option (KOTUKU_INSTALL           "Create installation targets" ON)
option (LINKED_PACKAGES          "Link installed package versions to their SDK source directories" OFF)
option (KOTUKU_VLOG              "Enable verbose log messages in the generated binaries" OFF)
option (KOTUKU_ICON_DEPENDENCIES "Track icon source files as dependencies for rebuilding the icon package." ON)
option (KOTUKU_NO_STRICT_ALIASING "Restore the former -fno-strict-aliasing policy (GCC/Clang)" OFF)
option (ORIGO_CONSOLE            "Build Origo as a Windows console application rather than a GUI application (Windows only)" OFF)
if (UNIX)
   option (RUN_ANYWHERE  "Create a build that can run directly from the main folder.  Typically used if redefining CMAKE_INSTALL_PREFIX" OFF)
else ()
   set (RUN_ANYWHERE ON)
endif ()
cmake_dependent_option (BUILD_TESTS "Enable Flute integration tests" ON
   "BUILD_TESTING;PROJECT_IS_TOP_LEVEL" OFF)
cmake_dependent_option (UNIT_TESTS "Enable compiled and embedded unit tests" OFF
   "BUILD_TESTING;PROJECT_IS_TOP_LEVEL" OFF)
option (BUILD_DEFS        "Build generated C/C++ headers and documentation as part of the default build" OFF)
option (DISABLE_SSL       "Disable built-in SSL support even if available on this system" OFF)
option (DISABLE_CRYPTO    "Disable Crypto API" OFF)
option (DISABLE_X11       "Disable X11 even if available on this system" OFF)
option (DISABLE_AUDIO     "Disable Audio API" OFF)
option (DISABLE_BACKSTAGE "Disable Backstage API" OFF)
option (DISABLE_DISPLAY   "Disable Display API" OFF)
option (DISABLE_DOCUMENT  "Disable Document API" OFF)
option (DISABLE_FONT      "Disable Font API" OFF)
option (DISABLE_HTTP      "Disable HTTP API" OFF)
option (DISABLE_LZMA      "Disable LZMA decompression support" OFF)
option (DISABLE_MP3       "Disable MP3 support" OFF)
option (DISABLE_NETWORK   "Disable Network API" OFF)
option (DISABLE_IMAGE     "Disable Image API" OFF)
option (DISABLE_JPEG      "Disable JPEG support" OFF)
option (DISABLE_SCINTILLA "Disable Scintilla API" OFF)
option (DISABLE_SVG       "Disable SVG support" OFF)
option (DISABLE_VECTOR    "Disable Vector API" OFF)
option (DISABLE_FILTERS   "Disable vector filter effects" OFF)
option (DISABLE_WEBSOCKET "Disable WebSocket API" OFF)
option (DISABLE_WEBRTC "Disable WebRTC support" OFF)
option (DISABLE_XSLT      "Disable XSLT API" OFF)
option (INSTALL_EXAMPLES  "Install the example scripts, typically for compiling a distribution" OFF)
option (INSTALL_INCLUDES  "Install the header files.  Turn this off for client releases." OFF)
option (INSTALL_TESTS     "Install the test programs." OFF)
option (ENABLE_ANALYSIS   "Enable run-time program analysis (with performance penalties) if available.  May negatively affect gdb." OFF)
option (GENERATE_DEBIAN_PKG "Generate Debian packaging files" OFF)
option (ENABLE_CPACK      "Enable CPack Windows packaging support" OFF)
option (FULL_OPTIMISATION "Use the highest levels of optimisation available" OFF)
option (ENABLE_SSL_BUNDLE_UPDATE "Enable the manual update_ssl_bundle target for downloading the SSL certificate bundle." OFF)

set (KOTUKU_NETWORK_SUPPORTED FALSE)
if (WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
   set (KOTUKU_NETWORK_SUPPORTED TRUE)
endif ()

if (NOT DISABLE_NETWORK AND NOT KOTUKU_NETWORK_SUPPORTED)
   message (STATUS "Network API disabled: unsupported platform '${CMAKE_SYSTEM_NAME}'.")
   set (DISABLE_NETWORK ON CACHE BOOL "Disable Network API" FORCE)
endif ()

get_property (KOTUKU_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)

if (KOTUKU_MULTI_CONFIG AND CMAKE_BUILD_TYPE STREQUAL "FastBuild")
   list (FIND CMAKE_CONFIGURATION_TYPES FastBuild KOTUKU_FASTBUILD_INDEX)
   if (KOTUKU_FASTBUILD_INDEX EQUAL -1)
      list (APPEND CMAKE_CONFIGURATION_TYPES FastBuild)
      set (CMAKE_CONFIGURATION_TYPES "${CMAKE_CONFIGURATION_TYPES}" CACHE STRING "Available build configurations" FORCE)
   endif ()
endif ()

set (CMAKE_CXX_STANDARD 20)
set (CMAKE_CXX_STANDARD_REQUIRED True)
set (CMAKE_C_STANDARD 11)
set (CMAKE_C_STANDARD_REQUIRED True)
set (CMAKE_POSITION_INDEPENDENT_CODE ON) # Enables -fPIC and -fPIE in gcc
set (CMAKE_EXPORT_COMPILE_COMMANDS ON)

set (BUILD_RPATH_USE_ORIGIN TRUE)

set (INCLUDE_OUTPUT "${PROJECT_SOURCE_DIR}/include/kotuku")
set (DOCS "${PROJECT_SOURCE_DIR}/docs/xml")

# Ensure the top-level include directory is visible to all builds and tools that
# run during the build (some generated-header steps and tools may compile
# helper sources outside target-specific include directories). This helps
# avoid C1083 errors when headers under include/kotuku are referenced.
include_directories("${PROJECT_SOURCE_DIR}/include")

set(REQUIRED_MODS core tiri xml xquery regex json)

if (KOTUKU_STATIC)
   set (BUILD_SHARED_LIBS OFF)
else ()
   set (BUILD_SHARED_LIBS ON)
endif ()

if (RUN_ANYWHERE)
   set (KOTUKU_ROOT "${CMAKE_INSTALL_PREFIX}")
   set (SHARE_TARGET .)
   set (CONFIG_TARGET "config")
   set (LIB_TARGET "lib")
   set (ORIGO_CMD_PATH "${CMAKE_INSTALL_PREFIX}")
else ()
   set (KOTUKU_ROOT "${CMAKE_INSTALL_PREFIX}/share/kotuku")
   set (SHARE_TARGET "share/kotuku")
   set (CONFIG_TARGET "${SHARE_TARGET}/config")
   set (LIB_TARGET "lib/kotuku")
   set (ORIGO_CMD_PATH "${CMAKE_INSTALL_PREFIX}/bin")
endif ()

set (ORIGO_CMD_TARGET "${ORIGO_CMD_PATH}/origo")

test_big_endian (SYSTEM_ENDIAN_STYLE)
if (SYSTEM_ENDIAN_STYLE EQUAL 0) # Little endian (Intel)
   set (REVERSE_BYTEORDER TRUE)
   set (LITTLE_ENDIAN TRUE)
endif ()

set (KOTUKU_OPENSSL_MINIMUM_VERSION 1.1.1)

if (NOT DISABLE_SSL)
   if (WIN32)
      # Win32 SSL support is supported natively
   else ()
      # Track automatically discovered paths separately so either library can be explicitly overridden.
      set (OPENSSL_AUTO_LIBRARIES)
      set (OPENSSL_SEARCH_SUFFIXES "${CMAKE_STATIC_LIBRARY_SUFFIX}")
      if (NOT KOTUKU_STATIC AND NOT KOTUKU_STATIC_OPENSSL)
         list (PREPEND OPENSSL_SEARCH_SUFFIXES "${CMAKE_SHARED_LIBRARY_SUFFIX}")
      endif ()
      foreach (LIB IN ITEMS OPENSSL_CRYPTO_LIBRARY OPENSSL_SSL_LIBRARY)
         if (NOT ${LIB} OR "${${LIB}}" STREQUAL "${KOTUKU_AUTO_${LIB}}")
            list (APPEND OPENSSL_AUTO_LIBRARIES ${LIB})
         else ()
            unset (KOTUKU_AUTO_${LIB} CACHE)
            if (${LIB} MATCHES "\\${CMAKE_STATIC_LIBRARY_SUFFIX}$")
               set (OPENSSL_SEARCH_SUFFIXES "${CMAKE_STATIC_LIBRARY_SUFFIX}")
            endif ()
         endif ()
      endforeach ()

      # FindOpenSSL needs the static preference before it creates imported targets to include private
      # dependencies.  Search for a complete pair of each type, discarding only incompatible automatic results.
      set (OPENSSL_SAVED_SUFFIXES "${CMAKE_FIND_LIBRARY_SUFFIXES}")
      foreach (SUFFIX IN LISTS OPENSSL_SEARCH_SUFFIXES)
         foreach (LIB IN LISTS OPENSSL_AUTO_LIBRARIES)
            if (NOT ${LIB} MATCHES "\\${SUFFIX}$")
               unset (${LIB} CACHE)
            endif ()
         endforeach ()

         if (SUFFIX STREQUAL CMAKE_STATIC_LIBRARY_SUFFIX)
            set (OPENSSL_USE_STATIC_LIBS TRUE)
         else ()
            set (OPENSSL_USE_STATIC_LIBS FALSE)
         endif ()
         set (CMAKE_FIND_LIBRARY_SUFFIXES "${SUFFIX}")
         find_package (OpenSSL ${KOTUKU_OPENSSL_MINIMUM_VERSION} QUIET COMPONENTS Crypto SSL)
         if (OpenSSL_FOUND)
            break ()
         endif ()
      endforeach ()
      set (CMAKE_FIND_LIBRARY_SUFFIXES "${OPENSSL_SAVED_SUFFIXES}")

      foreach (LIB IN LISTS OPENSSL_AUTO_LIBRARIES)
         set (KOTUKU_AUTO_${LIB} "${${LIB}}" CACHE INTERNAL "Automatically detected ${LIB}")
      endforeach ()

      if (NOT OpenSSL_FOUND)
         set (DISABLE_SSL TRUE)
      else ()
         set (CMAKE_REQUIRED_INCLUDES "${OPENSSL_INCLUDE_DIR}")
         check_include_file_cxx ("openssl/ssl.h" HAVE_OPENSSL_SSL_H)
         unset (CMAKE_REQUIRED_INCLUDES)
         if (NOT HAVE_OPENSSL_SSL_H)
            message (STATUS "OpenSSL libraries were found but openssl/ssl.h is missing. SSL support will be disabled.")
            set (DISABLE_SSL TRUE)
         elseif (NOT KOTUKU_STATIC AND UNIX AND NOT APPLE
               AND OPENSSL_CRYPTO_LIBRARY MATCHES "\\${CMAKE_STATIC_LIBRARY_SUFFIX}$")
            # Prevent modular shared libraries from re-exporting static OpenSSL archive symbols.
            set (KOTUKU_OPENSSL_STATIC_LINK_OPTIONS "LINKER:--exclude-libs,ALL")
         endif ()
      endif ()
   endif ()
endif ()

if (NOT DISABLE_X11)
   include (FindX11)
endif ()

if (MINGW) # Undo the use of 'lib' as the default prefix set by MinGW
   set(CMAKE_SHARED_LIBRARY_PREFIX "")
   set(CMAKE_STATIC_LIBRARY_PREFIX "")
endif ()

# MSVC-specific optimisation for Release builds
if (MSVC AND FULL_OPTIMISATION)
   include (CheckIPOSupported)
   check_ipo_supported (RESULT KOTUKU_IPO_SUPPORTED OUTPUT KOTUKU_IPO_ERROR LANGUAGES C CXX)
   if (KOTUKU_IPO_SUPPORTED)
      set (CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
   else ()
      message (WARNING "Full optimisation requested, but IPO is unavailable: ${KOTUKU_IPO_ERROR}")
   endif ()
   add_compile_options ("$<$<AND:$<CONFIG:Release>,$<COMPILE_LANG_AND_ID:C,MSVC>>:/Ox>"
      "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANG_AND_ID:CXX,MSVC>>:/Ox>")
endif ()

include_directories("${PROJECT_SOURCE_DIR}/include"
   "${PROJECT_SOURCE_DIR}/include/kotuku/3rdparty"
   "${CMAKE_CURRENT_BINARY_DIR}") # For config.h

	CHECK_CXX_SOURCE_COMPILES ("
#include <stdio.h>
int main() {
   printf(\"%lld\", 0x1122334455667788);
   return 0;
}"
	PRINTF64_LLD
   FAIL_REGEX "warning")

	CHECK_CXX_SOURCE_COMPILES ("
#include <stdio.h>
int main() {
   printf(\"%I64lld\", 0x1122334455667788);
   return 0;
}"
	PRINTF64_ID
   FAIL_REGEX "warning")

	CHECK_CXX_SOURCE_COMPILES ("
#include <stdio.h>
#include <inttypes.h>
int main() {
   printf(\"%\" PRId64, 0x1122334455667788);
   return 0;
}"
	PRINTF64_PRID
   FAIL_REGEX "warning")

check_cxx_source_compiles ("
#include <cstddef>
#include <cstdint>

struct Base {
   void *Pointer;
   uint16_t Count;
   ~Base() {}
};

struct Derived : public Base {
   int Value;
};

static_assert(offsetof(Derived, Value) < sizeof(Base));

int main() {
   return 0;
}"
   KOTUKU_CXX_REUSES_BASE_TAIL_PADDING)

if (KOTUKU_CXX_REUSES_BASE_TAIL_PADDING)
   message (STATUS "C++ compiler reuses base-class tail padding for derived fields.")
else ()
   message (STATUS "C++ compiler keeps derived fields after the full base-class size.")
endif ()

find_program (XXD_CMD "xxd")
find_program (OD_CMD "od")
find_program (ORIGO_CMD "origo" NO_DEFAULT_PATH PATHS "${ORIGO_CMD_PATH}")
find_file (IDL_C_SCRIPT "idl-c.tiri" PATHS "${PROJECT_SOURCE_DIR}/tools/idl")
find_file (IDL_COMPILE_SCRIPT "idl-compile.tiri" PATHS "${PROJECT_SOURCE_DIR}/tools/idl")
find_file (FLUTE_SCRIPT "flute.tiri" PATHS "${PROJECT_SOURCE_DIR}/tools")

set (KOTUKU_DEFS_AVAILABLE TRUE)

if (ORIGO_CMD STREQUAL "ORIGO_CMD-NOTFOUND")
   message (STATUS "Definition generation targets are unavailable because no installed Origo executable was found.")
   set (KOTUKU_DEFS_AVAILABLE FALSE)
   set (BUILD_DEFS OFF)
else ()
   if (BUILD_DEFS)
      message (STATUS "Definitions will be built with the Origo exe installed @ ${ORIGO_CMD}.")
   else ()
      message (STATUS "Definition generation is available with: cmake --build <build-dir> --target build_headers")
   endif ()
endif ()

if (BUILD_TESTS OR UNIT_TESTS)
   message (STATUS "Testing is enabled (Flute: ${BUILD_TESTS}, unit: ${UNIT_TESTS}).")
endif ()

if (IDL_C_SCRIPT STREQUAL "IDL_C_SCRIPT-NOTFOUND")
   message (FATAL_ERROR "The idl-c.tiri script was not found in ${PROJECT_SOURCE_DIR}/tools/idl")
endif ()

if (IDL_COMPILE_SCRIPT STREQUAL "IDL_COMPILE_SCRIPT-NOTFOUND")
   message (FATAL_ERROR "The idl-compile.tiri script was not found in ${PROJECT_SOURCE_DIR}/tools/idl")
endif ()

if (FLUTE_SCRIPT STREQUAL "FLUTE_SCRIPT-NOTFOUND")
   message (FATAL_ERROR "The flute.tiri script was not found in ${PROJECT_SOURCE_DIR}/tools")
endif ()

if (NOT MSVC)
   set (MATH_LINK m)
endif ()

if (WIN32)
   if (KOTUKU_STATIC)
      # NB: MinGW does not guarantee that libgcc and libstdc++ will be static even if these flags are specified.
      if ("${CMAKE_CXX_COMPILER_ID}" STREQUAL "GNU")
         add_link_options ("$<$<STREQUAL:$<TARGET_PROPERTY:TYPE>,EXECUTABLE>:-static;-static-libgcc;-static-libstdc++>")
      endif ()
      set (INIT_LINK "init-win" kotuku_static)
   else ()
      if (MINGW)
         add_link_options ("$<$<STREQUAL:$<TARGET_PROPERTY:TYPE>,EXECUTABLE>:-static>")
      endif ()
      set (INIT_LINK "init-win")
   endif ()
else ()
   # Note that compiling with -static in Linux is disabled because it appears to cause segfaults when writing __thread variables.
   if (KOTUKU_STATIC)
      set (INIT_LINK "init-unix" kotuku_static)
   else ()
      set (INIT_LINK "init-unix")
   endif ()
endif ()

if (BUILD_DEFS)
   add_custom_target (build_headers ALL COMMENT "Generate headers and definition files on the fly")
elseif (KOTUKU_DEFS_AVAILABLE)
   add_custom_target (build_headers COMMENT "Generate headers and definition files on demand")
else ()
   add_custom_target (build_headers
      COMMAND ${CMAKE_COMMAND} -E echo "Cannot generate definitions: install or build Origo, then reconfigure this build tree."
      COMMAND ${CMAKE_COMMAND} -E false
      COMMENT "Definition generation is unavailable")
endif ()

# --------------------------------------------------------------------------------------------------------------------
# Register generated header targets with the aggregate target while also making them discoverable for
# module-local dependency wiring in set_module_defaults().

function (register_generated_header_target ARG_TARGET)
   add_dependencies (build_headers ${ARG_TARGET})
   set_property (DIRECTORY APPEND PROPERTY KOTUKU_GENERATED_HEADER_TARGETS ${ARG_TARGET})
endfunction ()

# --------------------------------------------------------------------------------------------------------------------
# With on-demand generation, only the stamp belongs to the build tree.  Declaring checked-in headers as
# BYPRODUCTS lets Ninja follow compiler depfiles back to the generators even with BUILD_DEFS disabled.
function (definition_byproducts Result)
   if (BUILD_DEFS)
      set (${Result} BYPRODUCTS ${ARGN} PARENT_SCOPE)
   else ()
      set (${Result} "" PARENT_SCOPE)
   endif ()
endfunction ()

# --------------------------------------------------------------------------------------------------------------------
# Add generated header dependencies immediately when possible, otherwise queue them until all subdirectories have
# declared their targets.  This keeps normal builds parallel while avoiding missing generated headers in BUILD_DEFS
# configurations.

function (add_generated_header_dependencies ARG_TARGET)
   if (BUILD_DEFS)
      foreach (ARG_DEPENDENCY IN LISTS ARGN)
         if (TARGET ${ARG_TARGET} AND TARGET ${ARG_DEPENDENCY})
            add_dependencies (${ARG_TARGET} ${ARG_DEPENDENCY})
         else ()
            set_property (GLOBAL APPEND PROPERTY KOTUKU_PENDING_GENERATED_HEADER_DEPENDENCIES
               "${ARG_TARGET}|${ARG_DEPENDENCY}")
         endif ()
      endforeach ()
   endif ()
endfunction ()

function (resolve_generated_header_dependencies)
   if (BUILD_DEFS)
      get_property (KOTUKU_PENDING_HEADER_TARGETS GLOBAL PROPERTY KOTUKU_PENDING_GENERATED_HEADER_DEPENDENCIES)
      foreach (ARG_DEPENDENCY_PAIR IN LISTS KOTUKU_PENDING_HEADER_TARGETS)
         string (REPLACE "|" ";" ARG_DEPENDENCY_PARTS "${ARG_DEPENDENCY_PAIR}")
         list (GET ARG_DEPENDENCY_PARTS 0 ARG_TARGET)
         list (GET ARG_DEPENDENCY_PARTS 1 ARG_DEPENDENCY)
         if (TARGET ${ARG_TARGET} AND TARGET ${ARG_DEPENDENCY})
            add_dependencies (${ARG_TARGET} ${ARG_DEPENDENCY})
         endif ()
      endforeach ()
   endif ()
endfunction ()

# --------------------------------------------------------------------------------------------------------------------
# Use Flute to write tests against your code.  All Flute tests are integration tests, i.e. run them post-install
# against the target installation folder.
#
# The --no-crash-handler option is used because crash dump analysis is better without it.
#
# Use NO_HOST_FONTS for tests that compare rendered text with stored hashes.  Fonts installed on the host, such as Arial
# on Windows, would otherwise replace the bundled fallback fonts.  The test is given its own user: folder in the build
# tree, with an empty host font database that prevents a scan.  The temp: volume moves with it.

function (flute_test name path)
   if (BUILD_TESTS)
      cmake_parse_arguments (PARSE_ARGV 2 FLUTE "NO_HOST_FONTS" "" "LABELS")
      if (FLUTE_UNPARSED_ARGUMENTS)
         message (FATAL_ERROR "flute_test(${name}): unexpected arguments: ${FLUTE_UNPARSED_ARGUMENTS}")
      endif ()
      list (PREPEND FLUTE_LABELS ${name})
      if (RUN_ANYWHERE)
         set (FLUTE_EXE "${CMAKE_INSTALL_PREFIX}/origo")
      else ()
         set (FLUTE_EXE "${CMAKE_INSTALL_PREFIX}/bin/origo")
      endif ()
      set (FLUTE_OPTIONS "--no-crash-handler" "--log-warning" "--gfx-driver=headless")
      if (FLUTE_NO_HOST_FONTS)
         set (FLUTE_USER "${CMAKE_BINARY_DIR}/flute-user/${name}")
         file (WRITE "${FLUTE_USER}/config/host_fonts.cfg" "")
         list (APPEND FLUTE_OPTIONS "--set-volume" "user=${FLUTE_USER}/")
      endif ()
      get_filename_component(FLUTE_FULL_PATH "${path}" ABSOLUTE)
      add_test (NAME ${name}
         COMMAND "${FLUTE_EXE}" ${FLUTE_OPTIONS} "${FLUTE_SCRIPT}" "file=${FLUTE_FULL_PATH}"
         WORKING_DIRECTORY "${CMAKE_INSTALL_PREFIX}")
      set_tests_properties(${name} PROPERTIES LABELS "${FLUTE_LABELS}")
      if ("suite_network" IN_LIST FLUTE_LABELS)
         set_tests_properties(${name} PROPERTIES RESOURCE_LOCK network)
      endif ()
   endif ()
endfunction ()

# --------------------------------------------------------------------------------------------------------------------
# idl_gen() is used to generate both C/C++ headers and IDL strings from TDL files.

function (idl_gen)
   cmake_parse_arguments (PARSE_ARGV 0 IDLC "" "OUTPUT;APPEND_IDL;NAME" "ARGS;FILES;DEPENDS;BYPRODUCTS")

   if (KOTUKU_DEFS_AVAILABLE)
      if (DEFINED IDLC_NAME)
         set (OUTPUT_NAME ${IDLC_NAME})
      else ()
         string (REGEX REPLACE "[/:\.]" "_" OUTPUT_NAME ${IDLC_OUTPUT})
      endif ()

      if (DEFINED IDLC_FILES)
         list (APPEND IDLC_ARGS "files={" ${IDLC_FILES} "}")
      endif ()

      set (IDLC_STAMP "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/${OUTPUT_NAME}.stamp")
      set (IDLC_BYPRODUCTS "${IDLC_OUTPUT}" ${IDLC_BYPRODUCTS})

      foreach (ARG IN LISTS IDLC_ARGS)
         if (ARG MATCHES "^output-(defs|proto)=(.+)$")
            if (IS_ABSOLUTE "${CMAKE_MATCH_2}")
               list (APPEND IDLC_BYPRODUCTS "${CMAKE_MATCH_2}")
            else ()
               get_filename_component (IDLC_ARG_OUTPUT "${CMAKE_MATCH_2}" ABSOLUTE
                  BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
               list (APPEND IDLC_BYPRODUCTS "${IDLC_ARG_OUTPUT}")
            endif ()
         endif ()
      endforeach ()

      list (APPEND COMMAND_LIST COMMAND ${CMAKE_COMMAND} -E echo
         "[idl_gen] ${ORIGO_CMD} ${IDL_C_SCRIPT} --log-warning src=${ARGV0} output=${IDLC_OUTPUT} sdk=${PROJECT_SOURCE_DIR} ${IDLC_ARGS}")
      list (APPEND COMMAND_LIST COMMAND ${ORIGO_CMD} ${IDL_C_SCRIPT} "--log-warning" "src=${ARGV0}"
         "output=${IDLC_OUTPUT}" "sdk=${PROJECT_SOURCE_DIR}" ${IDLC_ARGS})

      if (DEFINED IDLC_APPEND_IDL)
         if (IS_ABSOLUTE "${IDLC_APPEND_IDL}")
            list (APPEND IDLC_BYPRODUCTS "${IDLC_APPEND_IDL}")
         else ()
            get_filename_component (IDLC_APPEND_IDL_OUTPUT "${IDLC_APPEND_IDL}" ABSOLUTE
               BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
            list (APPEND IDLC_BYPRODUCTS "${IDLC_APPEND_IDL_OUTPUT}")
         endif ()

         list (APPEND COMMAND_LIST COMMAND ${CMAKE_COMMAND} -E echo
            "[idl_gen] ${ORIGO_CMD} ${IDL_COMPILE_SCRIPT} --log-warning src=${ARGV0} output=${IDLC_APPEND_IDL} sdk=${PROJECT_SOURCE_DIR} format=c append")
         list (APPEND COMMAND_LIST COMMAND ${ORIGO_CMD} ${IDL_COMPILE_SCRIPT} "--log-warning" "src=${ARGV0}"
            "output=${IDLC_APPEND_IDL}" "sdk=${PROJECT_SOURCE_DIR}" "format=c" "append")
      endif ()

      list (REMOVE_DUPLICATES IDLC_BYPRODUCTS)

      definition_byproducts (OUTPUTS ${IDLC_BYPRODUCTS})
      add_custom_command (OUTPUT "${IDLC_STAMP}"
         ${OUTPUTS}
         ${COMMAND_LIST}
         COMMAND ${CMAKE_COMMAND} -E touch "${IDLC_STAMP}"
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
         DEPENDS ${ARGV0} ${IDLC_DEPENDS}
         COMMENT "Generating C header file ${IDLC_OUTPUT} from ${ARGV0}"
         VERBATIM)

      add_custom_target (${OUTPUT_NAME} DEPENDS "${IDLC_STAMP}")

      register_generated_header_target (${OUTPUT_NAME})
   else ()
      message (STATUS "The generation of ${IDLC_OUTPUT} will be skipped.")
   endif ()
endfunction ()

# --------------------------------------------------------------------------------------------------------------------
# idl_compile() is used to generate universal IDL strings
# Always provide a full path for OUTPUT

function (idl_compile)
   cmake_parse_arguments (PARSE_ARGV 0 IDLC "" "OUTPUT;NAME" "ARGS;DEPENDS")

   if (KOTUKU_DEFS_AVAILABLE)
      if (DEFINED IDLC_NAME)
         set (OUTPUT_NAME ${IDLC_NAME})
      else ()
         string (REGEX REPLACE "[/:\.]" "_" OUTPUT_NAME ${IDLC_OUTPUT})
      endif ()

      set (IDLC_STAMP "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/${OUTPUT_NAME}.stamp")

      definition_byproducts (OUTPUTS ${IDLC_OUTPUT})
      add_custom_command (OUTPUT "${IDLC_STAMP}"
         ${OUTPUTS}
         COMMAND ${CMAKE_COMMAND} -E echo
            "[idl_compile] ${ORIGO_CMD} ${IDL_COMPILE_SCRIPT} --log-warning src=${ARGV0} output=${IDLC_OUTPUT} sdk=${PROJECT_SOURCE_DIR} format=c ${IDLC_ARGS}"
         COMMAND "${ORIGO_CMD}" "${IDL_COMPILE_SCRIPT}" "--log-warning" "src=${ARGV0}" "output=${IDLC_OUTPUT}" "sdk=${PROJECT_SOURCE_DIR}" "format=c" ${IDLC_ARGS}
         COMMAND ${CMAKE_COMMAND} -E touch "${IDLC_STAMP}"
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
         DEPENDS ${ARGV0} ${IDLC_DEPENDS}
         COMMENT "Producing definition file ${IDLC_OUTPUT} from ${ARGV0}"
         VERBATIM)

      add_custom_target (${OUTPUT_NAME} DEPENDS "${IDLC_STAMP}")

      register_generated_header_target (${OUTPUT_NAME})
   else ()
      message (STATUS "The generation of ${IDLC_OUTPUT} will be skipped.")
   endif ()
endfunction ()

# --------------------------------------------------------------------------------------------------------------------
# This is a convenience function that configures the default settings needed for Kotuku modules

function (set_module_defaults ARG_TARGET ARG_NAMESPACE)
   target_include_directories (${ARG_TARGET} PRIVATE "${PROJECT_SOURCE_DIR}/include")

   add_compile_definitions ("MOD_NAME=${ARG_TARGET}" "MOD_NAMESPACE=${ARG_NAMESPACE}")

   if (MSVC)

   else ()
      # Collect code and data that is never referenced
      target_link_options (${ARG_TARGET} PRIVATE "$<${GCC_COMPAT}:$<LINK_ONLY:LINKER:--gc-sections>>")
   endif ()

   if (KOTUKU_STATIC)
      set_target_properties (${ARG_TARGET}
         PROPERTIES
         CXX_STANDARD 20)
   else ()
      if (NOT MSVC)
         target_link_options (${ARG_TARGET} PRIVATE $<$<CONFIG:Release>:-s>)
      endif ()

      set_target_properties (${ARG_TARGET}
         PROPERTIES
         PREFIX ""
         CXX_STANDARD 20
         POSITION_INDEPENDENT_CODE ON
         LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/release/lib"
         RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/release/lib")

      if (KOTUKU_INSTALL)
         if (WIN32)
            install(TARGETS ${ARG_TARGET} RUNTIME DESTINATION "${LIB_TARGET}")
         else ()
            install(TARGETS ${ARG_TARGET}
               RUNTIME DESTINATION "${LIB_TARGET}"
               ARCHIVE DESTINATION "${LIB_TARGET}"
               LIBRARY DESTINATION "${LIB_TARGET}")
         endif ()
      endif ()
   endif ()

   add_generated_header_dependencies (${ARG_TARGET} core_defs module_defs)
   get_property (KOTUKU_LOCAL_HEADER_TARGETS DIRECTORY PROPERTY KOTUKU_GENERATED_HEADER_TARGETS)
   if (BUILD_DEFS AND KOTUKU_LOCAL_HEADER_TARGETS)
      add_dependencies (${ARG_TARGET} ${KOTUKU_LOCAL_HEADER_TARGETS})
   endif ()
endfunction ()

# --------------------------------------------------------------------------------------------------------------------
# 64-bit checks

if (CMAKE_SIZEOF_VOID_P EQUAL 8)
   message (STATUS "This will be a 64-bit build for processor arch ${CMAKE_HOST_SYSTEM_PROCESSOR}")
   set (_LP64 ON) # Used by config.h
#   set (KOTUKU_ARCH "-m64")
else ()
   message (STATUS "This will be a 32-bit build for processor arch ${CMAKE_HOST_SYSTEM_PROCESSOR}")
#   set (KOTUKU_ARCH "-m32")
endif ()

# --------------------------------------------------------------------------------------------------------------------
# SIMD baseline.  SSE4.2 is the mandatory floor for all x86/x86-64 builds (guaranteed on any 64-bit CPU from ~2008
# onwards).  This unlocks SSE4.2 intrinsics for scalar codegen and lets the compiler auto-vectorise with the full
# SSE1-4.2 instruction set.  AVX2 remains an opt-in, per-function path gated by simd_has_avx2() at run time -- see
# src/link/simd.h.  Non-x86 targets (ARM/AArch64, Apple Silicon) are unaffected.

if (CMAKE_SYSTEM_PROCESSOR MATCHES "(x86_64|amd64|AMD64|i[3-6]86|x86)")
   if (MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
      # MSVC has no /arch:SSE4.2 flag (its /arch jumps SSE2 -> AVX) and SSE4.2 intrinsics are always available
      # without a flag, so no compile option is required to guarantee the baseline for the MSVC toolchain.
      message (STATUS "SIMD baseline: SSE4.2 (MSVC intrinsics available unconditionally)")
   else ()
      # GCC/Clang (including clang-cl) require an explicit flag to raise the baseline above SSE2.
      message (STATUS "SIMD baseline: SSE4.2 (-msse4.2)")
      add_compile_options ("-msse4.2")
   endif ()
endif ()

if (KOTUKU_VLOG)
   add_compile_definitions ("_DEBUG")
endif ()

# Set system-specific compiler flags

if (MSVC)
   # Turn off ugly warnings
   add_compile_definitions ("_CRT_SECURE_NO_WARNINGS")

   # Use NODEFAULTLIB to override sub-projects linking to incorrect standard libraries.
   # https://learn.microsoft.com/en-us/previous-versions/visualstudio/visual-studio-6.0/aa267384(v=vs.60)?redirectedfrom=MSDN

   if (KOTUKU_VLOG)
      set (CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDebugDLL")
      add_link_options ("/NODEFAULTLIB:libc.lib" "/NODEFAULTLIB:libcmt.lib" "/NODEFAULTLIB:libc.lib" "/NODEFAULTLIB:libcmtd.lib" "/NODEFAULTLIB:msvcrt.lib")
   else ()
      set (CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
      add_link_options ("/NODEFAULTLIB:libcmt.lib" "/NODEFAULTLIB:libcmtd.lib" "/NODEFAULTLIB:msvcrtd.lib")
   endif ()

   # add_link_options ("/VERBOSE:LIB")
   if (ENABLE_ANALYSIS)
      # Note that this option is not compatible with /ZI (edit-and-continue).  To rectify complaints about the asan DLL, you may also need a line like this one added to each entry in launch.vs.json:
      # "env": { "Path": "${env:Path};C:\\Program Files\\Microsoft Visual Studio\\2022\\Community\\VC\\Tools\\MSVC\\14.38.33130\\bin\\Hostx64\\x64" }
      add_compile_options ("/fsanitize=address")
      add_link_options ("/fsanitize=address")
   endif ()

   # Remove CMake's default exception model so it does not conflict with the configuration-specific flags below.
   string (REGEX REPLACE "(^|[ \t])[-/]EHsc([ \t]|$)" "\\1\\2" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")

   # We don't use exceptions in optimised configurations, so disable exception support there.
   add_compile_definitions ("$<$<OR:$<CONFIG:Release>,$<CONFIG:FastBuild>>:_HAS_EXCEPTIONS=0>")
   add_compile_options (
      "$<$<AND:$<COMPILE_LANGUAGE:CXX>,$<OR:$<CONFIG:Release>,$<CONFIG:FastBuild>>>:/EHs-c->"
      "$<$<AND:$<COMPILE_LANGUAGE:CXX>,$<OR:$<CONFIG:Release>,$<CONFIG:FastBuild>>>:/GR>"
      "$<$<AND:$<COMPILE_LANGUAGE:CXX>,$<NOT:$<OR:$<CONFIG:Release>,$<CONFIG:FastBuild>>>>:/EHsc>")

   # Specifying the fast FP option shows no discernible improvement in benchmarked release builds.
else ()
   # Strict aliasing follows the compiler default.  KOTUKU_NO_STRICT_ALIASING restores -fno-strict-aliasing as a
   # rollback.  Non-MSVC Windows builds (deprecated) keep the flag because Windows-only sources contain known
   # incompatible accesses.

   if (CMAKE_SYSTEM_NAME STREQUAL "Darwin")
      add_compile_definitions ("_DARWIN_C_SOURCE")
   elseif (CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_SYSTEM_NAME STREQUAL "Android")
      add_compile_definitions ("_GNU_SOURCE")
      add_compile_options (-fdata-sections -ffunction-sections "$<$<COMPILE_LANGUAGE:C>:-Wno-pointer-sign>")
   elseif (WIN32)
      add_compile_definitions ("_WIN32")
      add_compile_options (-U__unix__ -fdata-sections -ffunction-sections
         "$<$<COMPILE_LANGUAGE:C,CXX>:-fno-strict-aliasing>" "$<$<COMPILE_LANGUAGE:C>:-Wno-pointer-sign>")
      if (PRINTF64_ID)
         add_compile_definitions ("PRINTF64I")
      endif ()
      if (PRINTF64_PRID)
         add_compile_definitions ("PRINTF64_PRID")
      endif ()
   endif ()

   if (KOTUKU_NO_STRICT_ALIASING)
      add_compile_options ("$<$<COMPILE_LANGUAGE:C,CXX>:-fno-strict-aliasing>")
   endif ()

   add_compile_options ("$<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CONFIG:Release>>:-fno-exceptions>")

   if (ENABLE_ANALYSIS)
      # NB: The use of dlclose() is not permitted when analysis is enabled because it upsets the log output.
      # In addition, gdb breakpoints are unlikely to work with these features enabled.
      add_compile_options (-fsanitize=address -fsanitize=leak)
      add_link_options (-fsanitize=address -fsanitize=leak)
      add_compile_definitions (ANALYSIS_ENABLED)
      set (DISABLE_AUDIO ON)
      if (NOT KOTUKU_STATIC)
         message (FATAL_ERROR "Address analysis requires the build to be compiled with KOTUKU_STATIC on.")
      endif ()
   endif ()

   add_compile_options (-Wall -Wno-empty-body -Wno-unused-result -Wno-format-zero-length
      -Wno-unused-but-set-variable -Wno-stringop-overflow)

   set (GCC_COMPAT "$<COMPILE_LANG_AND_ID:CXX,ARMClang,AppleClang,Clang,GNU>")
endif ()

# --------------------------------------------------------------------------------------------------------------------
# FastBuild configuration - optimised for compilation speed rather than runtime performance

set (KOTUKU_FASTBUILD_ENABLED FALSE)
if (CMAKE_BUILD_TYPE STREQUAL "FastBuild")
   set (KOTUKU_FASTBUILD_ENABLED TRUE)
elseif (KOTUKU_MULTI_CONFIG)
   list (FIND CMAKE_CONFIGURATION_TYPES FastBuild KOTUKU_FASTBUILD_INDEX)
   if (NOT KOTUKU_FASTBUILD_INDEX EQUAL -1)
      set (KOTUKU_FASTBUILD_ENABLED TRUE)
   endif ()
endif ()

if (KOTUKU_FASTBUILD_ENABLED)
   message (STATUS "FastBuild configuration enabled - optimising for compilation speed")

   if (MSVC)
      # MSVC: Use /Od for no optimisation, /MP for parallel compilation, /Z7 for minimal debug info
      add_compile_options ("$<$<CONFIG:FastBuild>:/Od;/MP>")

      # Disable exception handling for faster compilation (matches Release build behaviour)
      add_compile_definitions ("$<$<CONFIG:FastBuild>:_HAS_EXCEPTIONS=0>")
   else ()
      # GCC/Clang: Use -O0 for no optimisation, -g1 for minimal debug info
      add_compile_options ("$<$<CONFIG:FastBuild>:-O0;-g1>"
         "$<$<AND:$<CONFIG:FastBuild>,$<CXX_COMPILER_ID:GNU>>:-fno-var-tracking;-fno-var-tracking-assignments>"
         "$<$<AND:$<CONFIG:FastBuild>,$<COMPILE_LANGUAGE:CXX>>:-fno-exceptions>")
   endif ()
endif ()

if (UNIX AND NOT APPLE AND NOT ANDROID AND CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")
   option (KOTUKU_FAST_LINKER "Prefer mold, lld or gold for Debug and FastBuild" ON)
   if (KOTUKU_FAST_LINKER AND (KOTUKU_MULTI_CONFIG OR CMAKE_BUILD_TYPE MATCHES "^(Debug|FastBuild)$"))
      include (CheckLinkerFlag)
      foreach (LINKER mold lld gold)
         check_linker_flag (CXX "-fuse-ld=${LINKER}" KOTUKU_HAVE_${LINKER})
         if (KOTUKU_HAVE_${LINKER})
            add_link_options ("$<$<AND:$<CONFIG:Debug,FastBuild>,$<LINK_LANGUAGE:CXX>>:-fuse-ld=${LINKER}>")
            message (STATUS "Using ${LINKER} for Debug and FastBuild C++ links")
            break ()
         endif ()
      endforeach ()
   endif ()

   option (KOTUKU_SPLIT_DWARF "Emit separate .dwo debug information in Debug builds" OFF)
   if (KOTUKU_SPLIT_DWARF)
      add_compile_options ("$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:-gsplit-dwarf>")
   endif ()
endif ()

# Support for building Windows resource files with MINGW

if (MINGW)
  set (CMAKE_RC_COMPILER_INIT windres)
  enable_language (RC)
  set (CMAKE_RC_COMPILE_OBJECT "<CMAKE_RC_COMPILER> -O coff -i <SOURCE> -o <OBJECT>")
endif (MINGW)

# --------------------------------------------------------------------------------------------------------------------
# Sub-libraries are defined as linkable objects so that they work correctly between static and modular builds.

add_library(linear_rgb OBJECT src/link/linear_rgb.cpp)
add_library(unicode OBJECT src/link/unicode.cpp)
add_library(base64 OBJECT src/link/base64.cpp)

if (UNIT_TESTS)
   add_executable (test_unicode src/link/tests/test_unicode.cpp)
   target_link_libraries (test_unicode PRIVATE unicode)
   set_target_properties (test_unicode PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
   add_test (NAME unicode_scalar_values COMMAND test_unicode)
   set_tests_properties (unicode_scalar_values PROPERTIES LABELS unicode)
endif ()

# --------------------------------------------------------------------------------------------------------------------

set(CMAKE_INSTALL_RPATH "$ORIGIN/lib")

include(ExternalProject)

# Propagate toolchain paths and list-valued launchers through ExternalProject's argument lists.
set (KOTUKU_EXTERNAL_TOOLCHAIN "")
foreach (LANG C CXX)
   list (APPEND KOTUKU_EXTERNAL_TOOLCHAIN "-DCMAKE_${LANG}_COMPILER:FILEPATH=${CMAKE_${LANG}_COMPILER}")
   if (DEFINED CMAKE_${LANG}_COMPILER_LAUNCHER)
      string (REPLACE ";" "|" LAUNCHER "${CMAKE_${LANG}_COMPILER_LAUNCHER}")
      list (APPEND KOTUKU_EXTERNAL_TOOLCHAIN "-DCMAKE_${LANG}_COMPILER_LAUNCHER:STRING=${LAUNCHER}")
   endif ()
endforeach ()

# Build zlib as an external project so the source archive is downloaded only when required.
if (KOTUKU_STATIC)
   set (ZLIB_TARGET_TYPE STATIC)
   set (ZLIB_BUILD_SHARED OFF)
   set (ZLIB_BUILD_STATIC ON)

   if (WIN32)
      if (MSVC)
         set (ZLIB_LIB_PATH_RELEASE "${CMAKE_CURRENT_BINARY_DIR}/zlib/lib/zs.lib")
         set (ZLIB_LIB_PATH_DEBUG "${CMAKE_CURRENT_BINARY_DIR}/zlib/lib/zsd.lib")
      else ()
         set (ZLIB_LIB_PATH_RELEASE "${CMAKE_CURRENT_BINARY_DIR}/zlib/lib/libzs.a")
         set (ZLIB_LIB_PATH_DEBUG "${CMAKE_CURRENT_BINARY_DIR}/zlib/lib/libzsd.a")
      endif ()
      if (NOT KOTUKU_MULTI_CONFIG AND CMAKE_BUILD_TYPE STREQUAL "Debug")
         set (ZLIB_LIB_PATH "${ZLIB_LIB_PATH_DEBUG}")
      else ()
         set (ZLIB_LIB_PATH "${ZLIB_LIB_PATH_RELEASE}")
      endif ()
   else ()
      set (ZLIB_LIB_PATH "${CMAKE_CURRENT_BINARY_DIR}/zlib/lib/libz.a")
   endif ()

   set (ZLIB_BUILD_BYPRODUCTS ${ZLIB_LIB_PATH})
   if (WIN32)
      list (APPEND ZLIB_BUILD_BYPRODUCTS ${ZLIB_LIB_PATH_DEBUG})
   endif ()
else ()
   set (ZLIB_TARGET_TYPE SHARED)
   set (ZLIB_BUILD_SHARED ON)
   set (ZLIB_BUILD_STATIC OFF)

   if (WIN32)
      if (MSVC)
         set (ZLIB_IMPLIB_PATH_RELEASE "${CMAKE_CURRENT_BINARY_DIR}/zlib/lib/z.lib")
         set (ZLIB_IMPLIB_PATH_DEBUG "${CMAKE_CURRENT_BINARY_DIR}/zlib/lib/zd.lib")
      else ()
         set (ZLIB_IMPLIB_PATH_RELEASE "${CMAKE_CURRENT_BINARY_DIR}/zlib/lib/libz.dll.a")
         set (ZLIB_IMPLIB_PATH_DEBUG "${CMAKE_CURRENT_BINARY_DIR}/zlib/lib/libzd.dll.a")
      endif ()
      set (ZLIB_RUNTIME_PATH_RELEASE "${CMAKE_CURRENT_BINARY_DIR}/zlib/bin/z.dll")
      set (ZLIB_RUNTIME_PATH_DEBUG "${CMAKE_CURRENT_BINARY_DIR}/zlib/bin/zd.dll")
      if (NOT KOTUKU_MULTI_CONFIG AND CMAKE_BUILD_TYPE STREQUAL "Debug")
         set (ZLIB_IMPLIB_PATH "${ZLIB_IMPLIB_PATH_DEBUG}")
         set (ZLIB_RUNTIME_PATH "${ZLIB_RUNTIME_PATH_DEBUG}")
      else ()
         set (ZLIB_IMPLIB_PATH "${ZLIB_IMPLIB_PATH_RELEASE}")
         set (ZLIB_RUNTIME_PATH "${ZLIB_RUNTIME_PATH_RELEASE}")
      endif ()
   elseif (APPLE)
      set (ZLIB_RUNTIME_PATH "${CMAKE_CURRENT_BINARY_DIR}/zlib/lib/libz.dylib")
   else ()
      set (ZLIB_RUNTIME_PATH "${CMAKE_CURRENT_BINARY_DIR}/zlib/lib/libz.so")
   endif ()

   set (ZLIB_BUILD_BYPRODUCTS ${ZLIB_RUNTIME_PATH})
   if (WIN32)
      list (APPEND ZLIB_BUILD_BYPRODUCTS
         ${ZLIB_IMPLIB_PATH}
         ${ZLIB_RUNTIME_PATH_DEBUG}
         ${ZLIB_IMPLIB_PATH_DEBUG})
   endif ()
endif ()

list (REMOVE_DUPLICATES ZLIB_BUILD_BYPRODUCTS)

set (ZLIB_CMAKE_ARGS
   -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>
   -DCMAKE_INSTALL_BINDIR=bin
   -DCMAKE_INSTALL_LIBDIR=lib
   -DCMAKE_INSTALL_INCLUDEDIR=include
   -DCMAKE_INSTALL_MANDIR=share/man
   -DCMAKE_INSTALL_DOCDIR=share/doc
   -DCMAKE_POSITION_INDEPENDENT_CODE=ON)
list (APPEND ZLIB_CMAKE_ARGS
   -DZLIB_BUILD_SHARED=${ZLIB_BUILD_SHARED}
   -DZLIB_BUILD_STATIC=${ZLIB_BUILD_STATIC}
   -DZLIB_BUILD_TESTING=OFF
   -DZLIB_INSTALL=ON)

if (NOT KOTUKU_MULTI_CONFIG)
   list (APPEND ZLIB_CMAKE_ARGS -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE})
endif ()

string (CONCAT ZLIB_URL_HASH
   "SHA512=16fea4df307a68cf0035858abe2fd550250618a97590e202037acd18a666f57afc10f8836cbbd"
   "472d54a0e76539d0e558cb26f059d53de52ff90634bbf4f47d4")

ExternalProject_Add(zlib-project
   URL https://github.com/madler/zlib/archive/refs/tags/v1.3.2.tar.gz
   URL_HASH ${ZLIB_URL_HASH}
   DOWNLOAD_EXTRACT_TIMESTAMP TRUE
   PREFIX "${CMAKE_CURRENT_BINARY_DIR}/zlib"
   INSTALL_DIR "${CMAKE_CURRENT_BINARY_DIR}/zlib"
   BUILD_BYPRODUCTS
      ${ZLIB_BUILD_BYPRODUCTS}
   LIST_SEPARATOR "|"
   CMAKE_CACHE_ARGS ${KOTUKU_EXTERNAL_TOOLCHAIN}
   CMAKE_ARGS
      ${ZLIB_CMAKE_ARGS}
   BUILD_ALWAYS FALSE
)

ExternalProject_Get_Property(zlib-project install_dir)
set (ZLIB_HEADERS "${install_dir}/include")

file (MAKE_DIRECTORY ${ZLIB_HEADERS})

add_library(zlib ${ZLIB_TARGET_TYPE} IMPORTED)

if (KOTUKU_STATIC AND WIN32 AND KOTUKU_MULTI_CONFIG)
   set_target_properties(zlib PROPERTIES
      IMPORTED_CONFIGURATIONS "DEBUG;RELEASE;RELWITHDEBINFO;MINSIZEREL"
      IMPORTED_LOCATION_DEBUG ${ZLIB_LIB_PATH_DEBUG}
      IMPORTED_LOCATION_RELEASE ${ZLIB_LIB_PATH_RELEASE}
      IMPORTED_LOCATION_RELWITHDEBINFO ${ZLIB_LIB_PATH_RELEASE}
      IMPORTED_LOCATION_MINSIZEREL ${ZLIB_LIB_PATH_RELEASE}
      INTERFACE_INCLUDE_DIRECTORIES ${ZLIB_HEADERS})
elseif (KOTUKU_STATIC)
   set_target_properties(zlib PROPERTIES
      IMPORTED_LOCATION ${ZLIB_LIB_PATH}
      INTERFACE_INCLUDE_DIRECTORIES ${ZLIB_HEADERS})
elseif (WIN32 AND KOTUKU_MULTI_CONFIG)
   set_target_properties(zlib PROPERTIES
      IMPORTED_CONFIGURATIONS "DEBUG;RELEASE;RELWITHDEBINFO;MINSIZEREL"
      IMPORTED_IMPLIB_DEBUG ${ZLIB_IMPLIB_PATH_DEBUG}
      IMPORTED_IMPLIB_RELEASE ${ZLIB_IMPLIB_PATH_RELEASE}
      IMPORTED_IMPLIB_RELWITHDEBINFO ${ZLIB_IMPLIB_PATH_RELEASE}
      IMPORTED_IMPLIB_MINSIZEREL ${ZLIB_IMPLIB_PATH_RELEASE}
      IMPORTED_LOCATION_DEBUG ${ZLIB_RUNTIME_PATH_DEBUG}
      IMPORTED_LOCATION_RELEASE ${ZLIB_RUNTIME_PATH_RELEASE}
      IMPORTED_LOCATION_RELWITHDEBINFO ${ZLIB_RUNTIME_PATH_RELEASE}
      IMPORTED_LOCATION_MINSIZEREL ${ZLIB_RUNTIME_PATH_RELEASE}
      INTERFACE_INCLUDE_DIRECTORIES ${ZLIB_HEADERS})
elseif (WIN32)
   set_target_properties(zlib PROPERTIES
      IMPORTED_IMPLIB ${ZLIB_IMPLIB_PATH}
      IMPORTED_LOCATION ${ZLIB_RUNTIME_PATH}
      INTERFACE_INCLUDE_DIRECTORIES ${ZLIB_HEADERS})
else ()
   set_target_properties(zlib PROPERTIES
      IMPORTED_LOCATION ${ZLIB_RUNTIME_PATH}
      INTERFACE_INCLUDE_DIRECTORIES ${ZLIB_HEADERS})
endif ()

add_dependencies(zlib zlib-project)

if (KOTUKU_INSTALL AND NOT KOTUKU_STATIC)
   if (WIN32)
      install(CODE
         "file(REMOVE
            \"\${CMAKE_INSTALL_PREFIX}/${LIB_TARGET}/lib/zlib1.dll\"
            \"\${CMAKE_INSTALL_PREFIX}/${LIB_TARGET}/lib/zlibd1.dll\"
            \"\${CMAKE_INSTALL_PREFIX}/${LIB_TARGET}/lib/zlib.lib\"
            \"\${CMAKE_INSTALL_PREFIX}/${LIB_TARGET}/lib/zlibd.lib\")")
      install(FILES ${ZLIB_RUNTIME_PATH_DEBUG} CONFIGURATIONS Debug DESTINATION "${LIB_TARGET}/lib")
      install(FILES ${ZLIB_IMPLIB_PATH_DEBUG} CONFIGURATIONS Debug DESTINATION "${LIB_TARGET}/lib")
      install(FILES ${ZLIB_RUNTIME_PATH_RELEASE}
         CONFIGURATIONS Release RelWithDebInfo MinSizeRel
         DESTINATION "${LIB_TARGET}/lib")
      install(FILES ${ZLIB_IMPLIB_PATH_RELEASE}
         CONFIGURATIONS Release RelWithDebInfo MinSizeRel
         DESTINATION "${LIB_TARGET}/lib")
   else ()
      install(DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/zlib/lib/"
         DESTINATION "${LIB_TARGET}/lib"
         FILES_MATCHING
            PATTERN "libz.so*"
            PATTERN "libz*.dylib"
            PATTERN "cmake" EXCLUDE
            PATTERN "pkgconfig" EXCLUDE)
   endif ()
elseif (KOTUKU_INSTALL AND KOTUKU_STATIC AND WIN32)
   install(CODE
      "file(REMOVE
         \"\${CMAKE_INSTALL_PREFIX}/${LIB_TARGET}/lib/z.dll\"
         \"\${CMAKE_INSTALL_PREFIX}/${LIB_TARGET}/lib/zd.dll\"
         \"\${CMAKE_INSTALL_PREFIX}/${LIB_TARGET}/lib/z.lib\"
         \"\${CMAKE_INSTALL_PREFIX}/${LIB_TARGET}/lib/zd.lib\")")
endif ()

if (NOT DISABLE_FONT)
   if (DEFINED SKIP_INSTALL_ALL)
      set (KOTUKU_ORIGINAL_SKIP_INSTALL_ALL "${SKIP_INSTALL_ALL}")
      set (KOTUKU_ORIGINAL_SKIP_INSTALL_ALL_DEFINED TRUE)
   else ()
      set (KOTUKU_ORIGINAL_SKIP_INSTALL_ALL_DEFINED FALSE)
   endif ()

   set (SKIP_INSTALL_ALL TRUE)

   # Freetype is built without external dependencies.  Normal variables override any cached option values.
   foreach (FT_DEP ZLIB BZIP2 PNG HARFBUZZ BROTLI)
      set (FT_DISABLE_${FT_DEP} ON)
   endforeach ()

   add_subdirectory (3rdparty/freetype-2.14.3)

   foreach (FT_DEP ZLIB BZIP2 PNG HARFBUZZ BROTLI)
      unset (FT_DISABLE_${FT_DEP})
   endforeach ()

   if (KOTUKU_ORIGINAL_SKIP_INSTALL_ALL_DEFINED)
      set (SKIP_INSTALL_ALL "${KOTUKU_ORIGINAL_SKIP_INSTALL_ALL}")
   else ()
      unset (SKIP_INSTALL_ALL)
   endif ()
   unset (KOTUKU_ORIGINAL_SKIP_INSTALL_ALL)
   unset (KOTUKU_ORIGINAL_SKIP_INSTALL_ALL_DEFINED)

   if (KOTUKU_INSTALL AND NOT KOTUKU_STATIC)
      install(CODE
         "file(REMOVE
            \"\${CMAKE_INSTALL_PREFIX}/${LIB_TARGET}/lib/freetype.dll\"
            \"\${CMAKE_INSTALL_PREFIX}/${LIB_TARGET}/lib/freetyped.dll\"
            \"\${CMAKE_INSTALL_PREFIX}/${LIB_TARGET}/lib/freetype.lib\"
            \"\${CMAKE_INSTALL_PREFIX}/${LIB_TARGET}/lib/freetyped.lib\")")
      install(CODE [=[
         file(REMOVE_RECURSE
            "${CMAKE_INSTALL_PREFIX}/include/freetype2"
            "${CMAKE_INSTALL_PREFIX}/lib/cmake/freetype")
         file(REMOVE
            "${CMAKE_INSTALL_PREFIX}/bin/freetype.dll"
            "${CMAKE_INSTALL_PREFIX}/bin/freetyped.dll"
            "${CMAKE_INSTALL_PREFIX}/lib/freetype.lib"
            "${CMAKE_INSTALL_PREFIX}/lib/freetyped.lib"
            "${CMAKE_INSTALL_PREFIX}/lib/pkgconfig/freetype2.pc")
         file(GLOB KOTUKU_STALE_FREETYPE_LIBS
            "${CMAKE_INSTALL_PREFIX}/lib/libfreetype*")
         if (KOTUKU_STALE_FREETYPE_LIBS)
            file(REMOVE ${KOTUKU_STALE_FREETYPE_LIBS})
         endif ()
      ]=])
      install(TARGETS freetype
         RUNTIME DESTINATION "${LIB_TARGET}/lib"
         LIBRARY DESTINATION "${LIB_TARGET}/lib"
         ARCHIVE DESTINATION "${LIB_TARGET}/lib")
   endif ()
endif ()

# --------------------------------------------------------------------------------------------------------------------
# Build libjpeg-turbo as an external project (only if JPEG and Image support is enabled)

if (NOT DISABLE_JPEG AND NOT DISABLE_IMAGE)
   if (MSVC)
      set(LIBJPEG_TURBO_LIB_PATH "${CMAKE_CURRENT_BINARY_DIR}/libjpeg-turbo/lib/jpeg-static.lib")
   else ()
      set(LIBJPEG_TURBO_LIB_PATH "${CMAKE_CURRENT_BINARY_DIR}/libjpeg-turbo/lib/libjpeg.a")
   endif ()

   set(LIBJPEG_TURBO_CMAKE_ARGS
      -DENABLE_SHARED=OFF
      -DENABLE_STATIC=ON
      -DWITH_TURBOJPEG=ON
      -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>
      -DCMAKE_INSTALL_LIBDIR=<INSTALL_DIR>/lib
      -DCMAKE_POSITION_INDEPENDENT_CODE=ON)

   if (NOT KOTUKU_MULTI_CONFIG)
      list(APPEND LIBJPEG_TURBO_CMAKE_ARGS -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE})
   endif ()

   if (WIN32)
      unset(LIBJPEG_TURBO_NASM_COMPILER)
      unset(LIBJPEG_TURBO_NASM_COMPILER CACHE)

      if (DEFINED CMAKE_ASM_NASM_COMPILER AND EXISTS "${CMAKE_ASM_NASM_COMPILER}")
         set(LIBJPEG_TURBO_NASM_COMPILER "${CMAKE_ASM_NASM_COMPILER}")
      elseif (DEFINED ENV{ASM_NASM} AND EXISTS "$ENV{ASM_NASM}")
         set(LIBJPEG_TURBO_NASM_COMPILER "$ENV{ASM_NASM}")
      else ()
         find_program(LIBJPEG_TURBO_NASM_COMPILER
            NAMES nasm yasm
            HINTS
               "$ENV{ProgramFiles}/NASM"
               "$ENV{ProgramW6432}/NASM"
               "C:/Program Files/NASM"
               "C:/Program Files (x86)/NASM"
            PATH_SUFFIXES
               ""
               bin)
      endif ()

      if (LIBJPEG_TURBO_NASM_COMPILER)
         cmake_path (CONVERT "${LIBJPEG_TURBO_NASM_COMPILER}" TO_CMAKE_PATH_LIST
            LIBJPEG_TURBO_NASM_COMPILER NORMALIZE)
         list(APPEND LIBJPEG_TURBO_CMAKE_ARGS
            -DCMAKE_ASM_NASM_COMPILER:FILEPATH=${LIBJPEG_TURBO_NASM_COMPILER})
         message(STATUS "libjpeg-turbo NASM compiler: ${LIBJPEG_TURBO_NASM_COMPILER}")
      endif ()
   endif ()

   ExternalProject_Add(libjpeg-turbo-project
      URL https://github.com/libjpeg-turbo/libjpeg-turbo/archive/refs/tags/3.1.1.tar.gz
      URL_HASH SHA512=4937b63a27818cdb5087091b2d78837f7f385fd6b4d3e3fcaf4d9ad2944fed4a00020dcacb33e9c2fd4b0f9d9851fb4051ed3da86f606aca5167357262a73e89
      DOWNLOAD_EXTRACT_TIMESTAMP TRUE
      PREFIX "${CMAKE_CURRENT_BINARY_DIR}/libjpeg-turbo"
      INSTALL_DIR "${CMAKE_CURRENT_BINARY_DIR}/libjpeg-turbo"
      BUILD_BYPRODUCTS ${LIBJPEG_TURBO_LIB_PATH}
      LIST_SEPARATOR "|"
      CMAKE_CACHE_ARGS ${KOTUKU_EXTERNAL_TOOLCHAIN}
      CMAKE_ARGS
         ${LIBJPEG_TURBO_CMAKE_ARGS}
      BUILD_ALWAYS FALSE
   )

   ExternalProject_Get_Property(libjpeg-turbo-project install_dir)
   set(LIBJPEG_TURBO_INCLUDE_DIRS "${install_dir}/include")

   # Create the directory so changing INTERFACE_INCLUDE_DIRECTORIES doesn't fail
   file(MAKE_DIRECTORY ${LIBJPEG_TURBO_INCLUDE_DIRS})

   add_library(libjpeg-turbo STATIC IMPORTED)

   set_target_properties(libjpeg-turbo PROPERTIES
      IMPORTED_LOCATION ${LIBJPEG_TURBO_LIB_PATH}
      INTERFACE_INCLUDE_DIRECTORIES ${LIBJPEG_TURBO_INCLUDE_DIRS})

   add_dependencies(libjpeg-turbo libjpeg-turbo-project)
endif()

# --------------------------------------------------------------------------------------------------------------------

if (NOT DISABLE_AUDIO)
   add_subdirectory (src/audio)
   list (APPEND LIB_LIST audio)
endif ()


if (NOT DISABLE_DISPLAY)
   add_subdirectory (src/display)
   list (APPEND LIB_LIST display)
endif ()

if ((NOT DISABLE_DOCUMENT) AND (NOT DISABLE_DISPLAY) AND (NOT DISABLE_VECTOR) AND (NOT DISABLE_FONT))
   add_subdirectory (src/document)
   list (APPEND LIB_LIST document)
endif ()

if (NOT DISABLE_FONT AND NOT DISABLE_DISPLAY)
   add_subdirectory (src/font)
   list (APPEND LIB_LIST font)
endif ()

if (NOT DISABLE_HTTP AND NOT DISABLE_NETWORK)
   add_subdirectory (src/http)
   list (APPEND LIB_LIST http)
endif ()

if (NOT DISABLE_LZMA)
   add_subdirectory (src/lzma)
   list (APPEND LIB_LIST lzma)
endif ()

if (NOT DISABLE_MP3 AND NOT DISABLE_AUDIO)
   add_subdirectory (src/mp3)
   list (APPEND LIB_LIST mp3)
endif ()

if (NOT DISABLE_NETWORK)
   add_subdirectory (src/network)
   list (APPEND LIB_LIST network)
endif ()

if (NOT DISABLE_CRYPTO)
   if (WIN32)
      add_subdirectory (src/crypto)
      list (APPEND LIB_LIST crypto)
   elseif (CMAKE_SYSTEM_NAME STREQUAL "Linux")
      add_subdirectory (src/crypto)
      list (APPEND LIB_LIST crypto)
   else ()
      message (STATUS "Crypto module disabled: unsupported platform '${CMAKE_SYSTEM_NAME}'.")
   endif ()
endif ()

if (NOT DISABLE_WEBSOCKET)
   if (TARGET network AND TARGET http AND TARGET crypto)
      add_subdirectory (src/websocket)
      list (APPEND LIB_LIST websocket)
   else ()
      message (STATUS "WebSocket module disabled: requires the Network, HTTP and Crypto modules.")
   endif ()
endif ()

if (NOT DISABLE_WEBRTC)
   if (TARGET network AND TARGET crypto)
      add_subdirectory (src/webrtc)
      if (TARGET webrtc)
         list (APPEND LIB_LIST webrtc)
      endif ()
   else ()
      message (STATUS "WebRTC disabled: requires the Network and Crypto modules.")
   endif ()
endif ()

if (NOT DISABLE_BACKSTAGE AND TARGET network AND TARGET websocket AND TARGET http)
   add_subdirectory (src/backstage)
   list (APPEND LIB_LIST backstage)
endif()

if (NOT DISABLE_IMAGE AND NOT DISABLE_DISPLAY)
   add_subdirectory (src/image)
   list (APPEND LIB_LIST image)
endif ()

if (NOT DISABLE_JPEG AND NOT DISABLE_IMAGE AND NOT DISABLE_DISPLAY)
   add_subdirectory (src/image_jpeg)
   list (APPEND LIB_LIST jpeg)
endif ()

if (NOT DISABLE_SCINTILLA AND NOT DISABLE_DISPLAY AND NOT DISABLE_VECTOR AND NOT DISABLE_FONT)
   add_subdirectory (src/scintilla)
   list (APPEND LIB_LIST scintilla)
endif ()

# The Terminal module is optional and maintained separately at https://github.com/kotuku-group/ghostty.  It is built
# if a developer has placed it in src/terminal.

if (EXISTS "${PROJECT_SOURCE_DIR}/src/terminal/CMakeLists.txt")
   add_subdirectory (src/terminal)
   list (APPEND LIB_LIST terminal)
endif ()

if (NOT DISABLE_SVG AND NOT DISABLE_VECTOR AND NOT DISABLE_DISPLAY AND NOT DISABLE_FONT)
   add_subdirectory (src/svg)
   list (APPEND LIB_LIST svg)
endif ()

if (NOT DISABLE_VECTOR AND NOT DISABLE_DISPLAY AND NOT DISABLE_FONT)
   add_subdirectory (src/vector)
   list (APPEND LIB_LIST vector)
endif ()

if (NOT DISABLE_FILTERS AND NOT DISABLE_VECTOR AND NOT DISABLE_DISPLAY AND NOT DISABLE_FONT)
   add_subdirectory (src/filter)
   list (APPEND LIB_LIST filter)
endif ()

list (APPEND LIB_LIST ${REQUIRED_MODS})

add_subdirectory (src/link)
add_subdirectory (src/core)

# Keep the executable and the bytecode producer on the same commit even when building just one target.
find_package (Git QUIET)
set (TIRI_BUILD_IDENTITY_CPP "${CMAKE_CURRENT_BINARY_DIR}/src/tiri/jitlib-generated/tiri_build_identity.cpp")
set (KOTUKU_VERSION_H "${CMAKE_CURRENT_BINARY_DIR}/src/origo/version.h")
add_custom_target (git_version_refresh
   COMMAND "${CMAKE_COMMAND}" "-DGIT_EXECUTABLE=${GIT_EXECUTABLE}" "-DSRC_DIR=${PROJECT_SOURCE_DIR}"
      "-DVERSION_OUT=${KOTUKU_VERSION_H}" "-DIDENTITY_OUT=${TIRI_BUILD_IDENTITY_CPP}"
      "-DKOTUKU_VERSION=${PROJECT_VERSION}" "-DKOTUKU_BUILD_TYPE=$<CONFIG>"
      -P "${PROJECT_SOURCE_DIR}/src/origo/generate_version.cmake"
   BYPRODUCTS "${KOTUKU_VERSION_H}" "${TIRI_BUILD_IDENTITY_CPP}"
   COMMENT "Refreshing Origo and Tiri build identity"
   VERBATIM)

add_subdirectory (src/tiri)
add_subdirectory (src/xml)
add_subdirectory (src/xquery)
add_subdirectory (src/json)
add_subdirectory (src/regex)

add_custom_target (required_mods DEPENDS ${REQUIRED_MODS})

add_subdirectory (src/origo)
add_subdirectory (packages)

option (KOTUKU_TIRI_DOCS "Configure the manual Tiri documentation targets" OFF)
if (KOTUKU_TIRI_DOCS AND EXISTS "${PROJECT_SOURCE_DIR}/docs/tiri/CMakeLists.txt")
   add_subdirectory (docs/tiri)
endif ()

add_subdirectory (apps)
add_subdirectory (tools/tiri_lsp)

foreach (DRIVER display-windows display-android display-wayland display-x11)
   add_generated_header_dependencies (${DRIVER} core_defs module_defs display_defs)
endforeach ()
add_generated_header_dependencies (display xml_defs regex_defs image_defs)
add_generated_header_dependencies (document display_defs font_defs svg_defs xml_defs xquery_defs)
add_generated_header_dependencies (filter display_defs font_defs image_defs vector_defs xml_defs)
add_generated_header_dependencies (font display_defs xml_defs)
add_generated_header_dependencies (http network_defs)
add_generated_header_dependencies (init-unix core_defs)
add_generated_header_dependencies (init-win core_defs)
add_generated_header_dependencies (jpeg display_defs image_defs)
add_generated_header_dependencies (json xml_defs)
add_generated_header_dependencies (base64 core_defs)
add_generated_header_dependencies (linear_rgb core_defs)
add_generated_header_dependencies (lzma core_defs)
add_generated_header_dependencies (mp3 audio_defs)
add_generated_header_dependencies (origo_cmd core_defs display_defs)
add_generated_header_dependencies (image display_defs)
add_generated_header_dependencies (scintilla display_defs font_defs vector_defs xml_defs)
add_generated_header_dependencies (svg display_defs filter_defs image_defs vector_defs xml_defs)
add_generated_header_dependencies (tiri core_defs display_defs regex_defs xml_defs)
add_generated_header_dependencies (unicode core_defs)
add_generated_header_dependencies (vector display_defs filter_defs font_defs image_defs xml_defs)
add_generated_header_dependencies (vector_common display_defs filter_defs font_defs image_defs xml_defs vector_defs)
add_generated_header_dependencies (xml xquery_defs)
add_generated_header_dependencies (xquery regex_defs xml_defs)
resolve_generated_header_dependencies ()

# --------------------------------------------------------------------------------------------------------------------
# Generate the platform configuration header

configure_file ("src/config.h.in" "kotuku/config.h" NEWLINE_STYLE UNIX)

file (GLOB_RECURSE KOTUKU_PUBLIC_HEADERS CONFIGURE_DEPENDS
   "${PROJECT_SOURCE_DIR}/include/kotuku/*.h"
   "${PROJECT_SOURCE_DIR}/include/kotuku/*.hpp")

add_library (kotuku_headers INTERFACE)
target_sources (kotuku_headers INTERFACE
   FILE_SET public_headers TYPE HEADERS
      BASE_DIRS "${PROJECT_SOURCE_DIR}/include"
      FILES ${KOTUKU_PUBLIC_HEADERS}
   FILE_SET generated_config TYPE HEADERS
      BASE_DIRS "${CMAKE_BINARY_DIR}"
      FILES "${CMAKE_BINARY_DIR}/kotuku/config.h")
target_include_directories (kotuku_headers INTERFACE
   "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
   "$<BUILD_INTERFACE:${CMAKE_BINARY_DIR}>"
   "$<INSTALL_INTERFACE:include>")

# --------------------------------------------------------------------------------------------------------------------
# Create a combined static library that links all modules together
# This breaks the circular dependencies by having a separate target own all the inter-module linkage

if (KOTUKU_STATIC)
   # Create an interface library that groups all modules together
   add_library (kotuku_static INTERFACE)

   target_link_libraries (kotuku_static INTERFACE kotuku_headers core ${LIB_LIST})

   message(STATUS "Created combined interface library 'kotuku_static' with modules: core ${LIB_LIST}")
endif ()

# --------------------------------------------------------------------------------------------------------------------
# Icons are installed as a zip file

if (KOTUKU_ICON_DEPENDENCIES)
   file(GLOB_RECURSE icon_files CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/data/icons/Default/*.svg")
endif ()

add_custom_command (
   OUTPUT  "${CMAKE_CURRENT_BINARY_DIR}/icons/Default.zip"
   COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/icons"
   COMMAND ${CMAKE_COMMAND} -E tar "cf" "${CMAKE_CURRENT_BINARY_DIR}/icons/Default.zip" --format=zip -- "."
   DEPENDS ${icon_files}
   WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/data/icons/Default"
   COMMENT "Zipping icons")

add_custom_target (icon_package ALL DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/icons/Default.zip")

# --------------------------------------------------------------------------------------------------------------------
# Archive category folders to include directory entries and exclude documentation in the root of data/patterns.
# Visual Studio can run the previous command line after CMake regenerates the project.  Have tar read the current
# folders at build time, and track the file list so additions and removals within a category also rebuild the ZIP.

set (pattern_dir "${PROJECT_SOURCE_DIR}/data/patterns")
set (pattern_zip "${CMAKE_CURRENT_BINARY_DIR}/patterns.zip")
set (pattern_folder_list "${CMAKE_CURRENT_BINARY_DIR}/pattern_folders.txt")
set (pattern_manifest "${CMAKE_CURRENT_BINARY_DIR}/pattern_manifest.txt")
file (GLOB_RECURSE pattern_files CONFIGURE_DEPENDS "${pattern_dir}/*/*")
file (GLOB pattern_entries CONFIGURE_DEPENDS LIST_DIRECTORIES true RELATIVE "${pattern_dir}" "${pattern_dir}/*")
set (pattern_categories)
foreach (entry IN LISTS pattern_entries)
   if (IS_DIRECTORY "${pattern_dir}/${entry}")
      list (APPEND pattern_categories "${entry}")
   endif ()
endforeach ()
list (SORT pattern_categories)
list (JOIN pattern_categories "\n" pattern_categories)
list (JOIN pattern_files "\n" pattern_assets)
file (CONFIGURE OUTPUT "${pattern_folder_list}" CONTENT "@pattern_categories@\n" @ONLY NEWLINE_STYLE LF)
file (CONFIGURE OUTPUT "${pattern_manifest}" CONTENT "@pattern_assets@\n" @ONLY NEWLINE_STYLE LF)

add_custom_command (
   OUTPUT  "${pattern_zip}"
   COMMAND ${CMAKE_COMMAND} -E tar "cf" "${pattern_zip}" --format=zip "--files-from=${pattern_folder_list}"
   DEPENDS "${pattern_folder_list}" "${pattern_manifest}" ${pattern_files}
   WORKING_DIRECTORY "${pattern_dir}"
   COMMENT "Zipping patterns"
   VERBATIM)

add_custom_target (pattern_package ALL DEPENDS "${pattern_zip}")

# --------------------------------------------------------------------------------------------------------------------
# Filter effects are installed as a zip file.  As with patterns, only the folders in data/effects are archived: the
# effect categories, and previews/ for preset metadata.
#
# Visual Studio runs the previous command line in the build that detects an added or removed folder, so the folder names
# are read from a file.  The manifest lists every asset so that additions and removals also trigger a rebuild.
#
# An archive without entries can't be mounted, so data/effects/previews must be present even if it has no metadata.

set (effect_dir "${PROJECT_SOURCE_DIR}/data/effects")
set (effect_zip "${CMAKE_CURRENT_BINARY_DIR}/effects.zip")
set (effect_folder_list "${CMAKE_CURRENT_BINARY_DIR}/effect_folders.txt")
set (effect_manifest "${CMAKE_CURRENT_BINARY_DIR}/effect_manifest.txt")
file (GLOB_RECURSE effect_files CONFIGURE_DEPENDS RELATIVE "${effect_dir}" "${effect_dir}/*/*")
set (effect_folders)
set (effect_depends)
foreach (entry IN LISTS effect_files)
   string (REGEX REPLACE "/.*" "" folder "${entry}")
   list (APPEND effect_folders "${folder}")
   list (APPEND effect_depends "${effect_dir}/${entry}")
endforeach ()
list (REMOVE_DUPLICATES effect_folders)
list (SORT effect_folders)
list (JOIN effect_folders "\n" effect_folders)
list (JOIN effect_files "\n" effect_files)
file (CONFIGURE OUTPUT "${effect_folder_list}" CONTENT "@effect_folders@\n" @ONLY NEWLINE_STYLE LF)
file (CONFIGURE OUTPUT "${effect_manifest}" CONTENT "@effect_files@\n" @ONLY NEWLINE_STYLE LF)

add_custom_command (
   OUTPUT  "${effect_zip}"
   COMMAND ${CMAKE_COMMAND} -E tar "cf" "${effect_zip}" --format=zip "--files-from=${effect_folder_list}"
   DEPENDS "${effect_folder_list}" "${effect_manifest}" ${effect_depends}
   WORKING_DIRECTORY "${effect_dir}"
   COMMENT "Zipping effects"
   VERBATIM)

add_custom_target (effect_package ALL DEPENDS "${effect_zip}")

# --------------------------------------------------------------------------------------------------------------------
# Bundle the SVG lighting environments.  Track the file list so removals also trigger a rebuild.

set (environment_dir "${PROJECT_SOURCE_DIR}/data/environments")
set (environment_zip "${CMAKE_CURRENT_BINARY_DIR}/environments.zip")
set (environment_list "${CMAKE_CURRENT_BINARY_DIR}/environments.txt")
file (GLOB_RECURSE environment_files CONFIGURE_DEPENDS "${environment_dir}/*.svg")
set (environment_entries "")
foreach (asset IN LISTS environment_files)
   file (RELATIVE_PATH entry "${environment_dir}" "${asset}")
   string (APPEND environment_entries "${entry}\n")
endforeach ()
file (CONFIGURE OUTPUT "${environment_list}" CONTENT "@environment_entries@" @ONLY NEWLINE_STYLE LF)

add_custom_command (
   OUTPUT  "${environment_zip}"
   COMMAND ${CMAKE_COMMAND} -E tar "cf" "${environment_zip}" --format=zip "--files-from=${environment_list}"
   DEPENDS "${environment_list}" ${environment_files}
   WORKING_DIRECTORY "${environment_dir}"
   COMMENT "Zipping lighting environments"
   VERBATIM)

add_custom_target (environment_package ALL DEPENDS "${environment_zip}")

# --------------------------------------------------------------------------------------------------------------------
# SSL Certificate Bundle Update

if (NOT DISABLE_SSL AND ENABLE_SSL_BUNDLE_UPDATE)
   set(SSL_BUNDLE_PATH "${PROJECT_SOURCE_DIR}/data/ssl/ca-bundle.crt")
   set(SSL_BUNDLE_UPDATE_SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/UpdateSslBundle.cmake")

   file(WRITE "${SSL_BUNDLE_UPDATE_SCRIPT}" [=[
if (NOT DEFINED SSL_BUNDLE_PATH)
   message(FATAL_ERROR "SSL_BUNDLE_PATH is not defined")
endif ()

get_filename_component(SSL_BUNDLE_DIR "${SSL_BUNDLE_PATH}" DIRECTORY)
file(MAKE_DIRECTORY "${SSL_BUNDLE_DIR}")

set(SSL_BUNDLE_URL "https://curl.se/ca/cacert.pem")

file(DOWNLOAD
   "${SSL_BUNDLE_URL}"
   "${SSL_BUNDLE_PATH}"
   TIMEOUT 30
   TLS_VERIFY ON
   STATUS SSL_BUNDLE_DOWNLOAD_STATUS)

list(GET SSL_BUNDLE_DOWNLOAD_STATUS 0 SSL_BUNDLE_DOWNLOAD_CODE)
list(GET SSL_BUNDLE_DOWNLOAD_STATUS 1 SSL_BUNDLE_DOWNLOAD_MESSAGE)

if (NOT SSL_BUNDLE_DOWNLOAD_CODE EQUAL 0)
   message(FATAL_ERROR "Failed to download ${SSL_BUNDLE_URL}: ${SSL_BUNDLE_DOWNLOAD_MESSAGE}")
endif ()

message(STATUS "Updated SSL certificate bundle: ${SSL_BUNDLE_PATH}")
]=])

   add_custom_target(update_ssl_bundle
      COMMAND ${CMAKE_COMMAND}
         "-DSSL_BUNDLE_PATH=${SSL_BUNDLE_PATH}"
         -P "${SSL_BUNDLE_UPDATE_SCRIPT}"
      COMMENT "Updating SSL certificate bundle"
      VERBATIM)
endif()

# --------------------------------------------------------------------------------------------------------------------
# Installation steps

if (KOTUKU_INSTALL)
   if (UNIX AND NOT APPLE)
      install (FILES "${PROJECT_SOURCE_DIR}/data/org.kotuku.Origo.desktop"
         DESTINATION "share/applications")
      #install (FILES "${PROJECT_SOURCE_DIR}/data/logos/kotuku-badge-ext.svg"
      #   DESTINATION "share/icons/hicolor/scalable/apps"
      #   RENAME "origo.svg")
      install (FILES "${PROJECT_SOURCE_DIR}/data/logos/kotuku_badge_16.png"
         DESTINATION "share/icons/hicolor/16x16/apps"
         RENAME "origo.png")
      install (FILES "${PROJECT_SOURCE_DIR}/data/logos/kotuku_badge_32.png"
         DESTINATION "share/icons/hicolor/32x32/apps"
         RENAME "origo.png")
      install (FILES "${PROJECT_SOURCE_DIR}/data/logos/kotuku_badge_256.png"
         DESTINATION "share/icons/hicolor/256x256/apps"
         RENAME "origo.png")
   endif ()

   if (INSTALL_INCLUDES)
      install (TARGETS kotuku_headers
         FILE_SET public_headers DESTINATION "include"
         FILE_SET generated_config DESTINATION "include")
   endif ()

   if (NOT DISABLE_SSL)
      install (FILES "${PROJECT_SOURCE_DIR}/data/ssl/ca-bundle.crt" DESTINATION "${CONFIG_TARGET}/ssl")
   endif ()

   if (NOT DISABLE_FONT)
      install (DIRECTORY "${PROJECT_SOURCE_DIR}/data/fonts/"
         DESTINATION "${CONFIG_TARGET}/fonts"
         PATTERN "NotoColorEmoji.ttf" EXCLUDE)
   endif ()

   install (FILES "${CMAKE_BINARY_DIR}/icons/Default.zip" DESTINATION "${CONFIG_TARGET}/styles/icons")
   install (FILES "${pattern_zip}" DESTINATION "${CONFIG_TARGET}/styles")
   install (FILES "${effect_zip}" DESTINATION "${CONFIG_TARGET}/styles")
   install (FILES "${environment_zip}" DESTINATION "${CONFIG_TARGET}/styles")

   install (DIRECTORY "${PROJECT_SOURCE_DIR}/apps/data" DESTINATION "${SHARE_TARGET}/apps")
   install (FILES
      "${PROJECT_SOURCE_DIR}/apps/find.tiri"
      "${PROJECT_SOURCE_DIR}/apps/paintbox.tiri"
      "${PROJECT_SOURCE_DIR}/apps/tuku.tiri"
      "${PROJECT_SOURCE_DIR}/apps/tuku_server.tiri"
      "${PROJECT_SOURCE_DIR}/apps/tuku_server_cfg.json"
      "${PROJECT_SOURCE_DIR}/apps/vuepoint.tiri"
      DESTINATION "${SHARE_TARGET}/apps")
   install (DIRECTORY "${PROJECT_SOURCE_DIR}/apps/vuepoint" DESTINATION "${SHARE_TARGET}/apps")

   if (INSTALL_EXAMPLES)
      install (FILES
         "${PROJECT_SOURCE_DIR}/examples/data/alarm.mp3"
         "${PROJECT_SOURCE_DIR}/examples/data/football.svg"
         "${PROJECT_SOURCE_DIR}/examples/data/mandril.png"
         "${PROJECT_SOURCE_DIR}/examples/data/wilhelm.mp3"
         DESTINATION "${SHARE_TARGET}/examples/data")

      install (FILES
         "${PROJECT_SOURCE_DIR}/examples/benchmark_particles.tiri"
         "${PROJECT_SOURCE_DIR}/examples/cellular.tiri"
         "${PROJECT_SOURCE_DIR}/examples/gamepad.tiri"
         "${PROJECT_SOURCE_DIR}/examples/gradients.tiri"
         "${PROJECT_SOURCE_DIR}/examples/image_filtering.tiri"
         "${PROJECT_SOURCE_DIR}/examples/spiral.tiri"
         "${PROJECT_SOURCE_DIR}/examples/supershape.tiri"
         "${PROJECT_SOURCE_DIR}/examples/wave.tiri"
         "${PROJECT_SOURCE_DIR}/examples/wavefunction.tiri"
         "${PROJECT_SOURCE_DIR}/examples/widgets.tiri"
         DESTINATION "${SHARE_TARGET}/examples")
   endif ()

   if (NOT KOTUKU_STATIC)
      file(RELATIVE_PATH install_origo_path "${CMAKE_INSTALL_PREFIX}" "${ORIGO_CMD_TARGET}${CMAKE_EXECUTABLE_SUFFIX}")
      configure_file("${PROJECT_SOURCE_DIR}/pkg/cmake/verify_install.cmake.in"
         "${CMAKE_CURRENT_BINARY_DIR}/verify_install.cmake" @ONLY)
      install (SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/verify_install.cmake")
   endif ()

   if (RUN_ANYWHERE)
      install (CODE "MESSAGE(STATUS \"\nKotuku has been installed to '${CMAKE_INSTALL_PREFIX}'.  You may need to add this folder to your PATH variable in order to run origo from the command-line.\")")
   else ()
      install (CODE "MESSAGE(STATUS \"\nKotuku has been installed to '${CMAKE_INSTALL_PREFIX}' and shared files are in '${KOTUKU_ROOT}'.\")")
   endif ()
endif ()

# --------------------------------------------------------------------------------------------------------------------
# Debian Package Generation.  Use in conjunction with tools/build-deb.sh to create a 'true' Debian package.
# Alternatively use tools/build-deb-tarball.sh to convert the standard release to a portable Debian package.

if (GENERATE_DEBIAN_PKG)
   # Detect system architecture
   if (CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
      set(DEBIAN_ARCH "amd64")
   elseif (CMAKE_SYSTEM_PROCESSOR MATCHES "i[3-6]86")
      set(DEBIAN_ARCH "i386")
   elseif (CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
      set(DEBIAN_ARCH "arm64")
   elseif (CMAKE_SYSTEM_PROCESSOR MATCHES "armv7")
      set(DEBIAN_ARCH "armhf")
   else()
      set(DEBIAN_ARCH "any")
   endif()

   # Get number of processors for parallel build
   include(ProcessorCount)
   ProcessorCount(NPROC)
   if(NPROC EQUAL 0)
      set(NPROC 1)
   endif()

   # Set version from project
   set(VERSION "${PROJECT_VERSION}")

   # Generate build date in Debian format
   string(TIMESTAMP BUILD_DATE "%a, %d %b %Y %H:%M:%S %z")

   # Set whether to install includes based on whether we're building dev package
   if (INSTALL_INCLUDES)
      set(INSTALL_INCLUDES_VAL "TRUE")
   else()
      set(INSTALL_INCLUDES_VAL "FALSE")
   endif()

   # Create debian directory in build folder
   file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/debian")

   # Generate debian control file
   configure_file(
      "${CMAKE_SOURCE_DIR}/pkg/debian/control.in"
      "${CMAKE_BINARY_DIR}/debian/control"
      @ONLY
   )

   # Generate debian rules file
   configure_file(
      "${CMAKE_SOURCE_DIR}/pkg/debian/rules.in"
      "${CMAKE_BINARY_DIR}/debian/rules"
      @ONLY
   )

   # Generate debian changelog
   # Try to get recent git commits for changelog entries
   if(GIT_FOUND AND EXISTS "${CMAKE_SOURCE_DIR}/.git")
      execute_process(
         COMMAND ${GIT_EXECUTABLE} log --oneline -n 5 --pretty=format:"  * %s"
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
         OUTPUT_VARIABLE GIT_LOG_ENTRIES
         OUTPUT_STRIP_TRAILING_WHITESPACE
         ERROR_QUIET
      )
      # Remove double quotes
      string(REPLACE "\"" "" GIT_LOG_ENTRIES "${GIT_LOG_ENTRIES}")
      # Replace newlines with spaces
      string(REPLACE "\n" " " GIT_LOG_ENTRIES "${GIT_LOG_ENTRIES}")
      # Replace carriage returns with spaces
      string(REPLACE "\r" " " GIT_LOG_ENTRIES "${GIT_LOG_ENTRIES}")
      # Replace tabs with spaces
      string(REPLACE "\t" " " GIT_LOG_ENTRIES "${GIT_LOG_ENTRIES}")
      set(CHANGELOG_ENTRIES "${GIT_LOG_ENTRIES}")
   else()
      set(CHANGELOG_ENTRIES "  * Release build")
   endif()

   configure_file(
      "${CMAKE_SOURCE_DIR}/pkg/debian/changelog.in"
      "${CMAKE_BINARY_DIR}/debian/changelog"
      @ONLY
   )

   # Copy static files
   file(COPY "${CMAKE_SOURCE_DIR}/pkg/debian/copyright"
        DESTINATION "${CMAKE_BINARY_DIR}/debian/")
   file(COPY "${CMAKE_SOURCE_DIR}/pkg/debian/compat"
        DESTINATION "${CMAKE_BINARY_DIR}/debian/")
   file(COPY "${CMAKE_SOURCE_DIR}/pkg/debian/kotuku.install"
        DESTINATION "${CMAKE_BINARY_DIR}/debian/")

   # Copy dev package install file if building with headers
   if (INSTALL_INCLUDES)
      file(COPY "${CMAKE_SOURCE_DIR}/pkg/debian/kotuku-dev.install"
           DESTINATION "${CMAKE_BINARY_DIR}/debian/")
   endif()

   # Make rules file executable
   file(CHMOD "${CMAKE_BINARY_DIR}/debian/rules" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)

   message(STATUS "Debian packaging files generated in ${CMAKE_BINARY_DIR}/debian/")
   message(STATUS "Use tools/build-deb.sh script to build the package")
endif()

# --------------------------------------------------------------------------------------------------------------------
# Windows Package Generation using CPack

if(WIN32 AND ENABLE_CPACK)
   # Detect Windows architecture for package naming
   if(CMAKE_SIZEOF_VOID_P EQUAL 8)
      set(WIN_ARCH "win64")
   else()
      set(WIN_ARCH "win32")
   endif()

   # Generate timestamp for release naming (matches existing pattern)
   string(TIMESTAMP RELEASE_DATE "%Y%m%d")

   # Basic package information
   set(CPACK_PACKAGE_NAME "Kotuku")
   set(CPACK_PACKAGE_VENDOR "Kotuku Open Group")
   set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
   set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Kotuku Application Framework")
   set(CPACK_PACKAGE_DESCRIPTION "A cross-platform application framework specialising in scalable user interfaces.")

   # Package file naming to match existing releases (kotuku-win64-YYYYMMDD)
   set(CPACK_PACKAGE_FILE_NAME "kotuku-${WIN_ARCH}-${RELEASE_DATE}")

   # Check for 7-Zip availability for SFX generation
   find_program(SEVENZIP_EXECUTABLE NAMES 7z 7za 7zip HINTS "C:/Program Files/7-Zip" "C:/Program Files (x86)/7-Zip")

   # Configure generators - ZIP for portable distribution, NSIS for installer, 7Z for SFX
   set(CPACK_GENERATOR "ZIP")
   if(SEVENZIP_EXECUTABLE)
      list(APPEND CPACK_GENERATOR "7Z")
      message(STATUS "7-Zip found at ${SEVENZIP_EXECUTABLE} - SFX support enabled")
   else()
      message(STATUS "7-Zip not found - SFX generation disabled")
   endif()

   if(NOT KOTUKU_STATIC)
      # Only provide NSIS installer for modular builds (static builds are portable)
      list(APPEND CPACK_GENERATOR "NSIS")
   endif()

   # ZIP Archive configuration (primary distribution method)
   set(CPACK_ARCHIVE_FILE_NAME "kotuku-${WIN_ARCH}-${RELEASE_DATE}")
   set(CPACK_SOURCE_IGNORE_FILES "/build/;/.git/;/\\\\.DS_Store")

   # NSIS installer configuration (for modular builds)
   if(NOT KOTUKU_STATIC)
      set(CPACK_NSIS_DISPLAY_NAME "Kotuku ${PROJECT_VERSION}")
      set(CPACK_NSIS_PACKAGE_NAME "Kotuku Runtime")
      set(CPACK_NSIS_INSTALLED_ICON_NAME "origo.exe")
      set(CPACK_NSIS_MUI_ICON "${PROJECT_SOURCE_DIR}/src/link/kotuku.ico")
      set(CPACK_NSIS_MUI_UNIICON "${PROJECT_SOURCE_DIR}/src/link/kotuku.ico")
      set(CPACK_NSIS_HELP_LINK "https://github.com/kotuku-group/kotuku")
      set(CPACK_NSIS_URL_INFO_ABOUT "https://github.com/kotuku-group/kotuku")
      set(CPACK_NSIS_CONTACT "support@kotuku.dev")

      # Create shortcuts for installer
      set(CPACK_NSIS_CREATE_ICONS_EXTRA
         "CreateShortCut '$SMPROGRAMS\\\\$STARTMENU_FOLDER\\\\Origo.lnk' '$INSTDIR\\\\origo.exe'"
         "CreateShortCut '$DESKTOP\\\\Origo.lnk' '$INSTDIR\\\\origo.exe'"
      )

      set(CPACK_NSIS_DELETE_ICONS_EXTRA
         "Delete '$SMPROGRAMS\\\\$STARTMENU_FOLDER\\\\Origo.lnk'"
         "Delete '$DESKTOP\\\\Origo.lnk'"
      )

      # Remove the class cache generated at runtime before removing installed directories.
      string(REPLACE "/" "\\\\" nsis_classes_cache "${CONFIG_TARGET}/classes.bin")
      set(CPACK_NSIS_EXTRA_UNINSTALL_COMMANDS "Delete '$INSTDIR\\\\${nsis_classes_cache}'")

      # Add to PATH for command-line access
      set(CPACK_NSIS_MODIFY_PATH ON)
      set(CPACK_MODULE_PATH "${PROJECT_SOURCE_DIR}/pkg/cpack" ${CMAKE_MODULE_PATH})

      # Installation directory
      if(CMAKE_SIZEOF_VOID_P EQUAL 8)
         set(CPACK_NSIS_INSTALL_ROOT "$PROGRAMFILES64")
      else()
         set(CPACK_NSIS_INSTALL_ROOT "$PROGRAMFILES")
      endif()
   endif()

   # Display the project licence in the installer.
   set(CPACK_RESOURCE_FILE_LICENSE "${PROJECT_SOURCE_DIR}/license.txt")

   # Install rules do not assign components.  Package the complete install tree so that
   # component-aware generators such as NSIS include all files.  INSTALL_EXAMPLES still
   # controls whether example scripts are included in the install tree.
   set(CPACK_MONOLITHIC_INSTALL ON)

   # Include CPack
   include(CPack)

   # Add custom SFX generation target if 7-Zip is available
   if(SEVENZIP_EXECUTABLE)
      set(SFX_STAGING_DIR "${CMAKE_BINARY_DIR}/sfx_temp")
      set(SFX_PACKAGE_DIR "Kotuku-${PROJECT_VERSION}")

      # Create SFX configuration file
      set(SFX_CONFIG_FILE "${CMAKE_BINARY_DIR}/sfx_config.txt")
      file(WRITE ${SFX_CONFIG_FILE}
";!@Install@!UTF-8!
Title=\"Kotuku ${PROJECT_VERSION}\"
BeginPrompt=\"Extract Kotuku to a directory of your choice.\"
ExtractTitle=\"Extracting Kotuku...\"
ExtractDialogText=\"Please wait while Kotuku is extracted.\"
InstallPath=\"%ProgramFiles%\\\\Kotuku\"
OverwriteMode=2
ExecuteFile=\"${SFX_PACKAGE_DIR}\\\\origo.exe\"
ExecuteParameters=\"\"
;!@InstallEnd@!
")

      add_custom_target(package_sfx
         COMMAND ${CMAKE_COMMAND} -E echo "Creating Self-Extracting Archive..."
         COMMAND ${CMAKE_COMMAND} -E remove_directory "${SFX_STAGING_DIR}"
         COMMAND ${CMAKE_COMMAND} -E make_directory "${SFX_STAGING_DIR}/${SFX_PACKAGE_DIR}"
         COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_INSTALL_PREFIX}" "${SFX_STAGING_DIR}/${SFX_PACKAGE_DIR}"
         COMMAND ${CMAKE_COMMAND} -E chdir "${SFX_STAGING_DIR}"
            ${SEVENZIP_EXECUTABLE} a -t7z -mx9 "${CMAKE_BINARY_DIR}/${CPACK_PACKAGE_FILE_NAME}-sfx.exe"
            "${SFX_PACKAGE_DIR}" -sfx
         WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
         COMMENT "Creating Self-Extracting Archive: ${CPACK_PACKAGE_FILE_NAME}-sfx.exe"
         DEPENDS install
         VERBATIM
      )

      message(STATUS "SFX target 'package_sfx' created - use 'cmake --build . --target package_sfx' to generate SFX")
   endif()

   # Summary message
   set(PACKAGE_TYPES "ZIP archive")
   if(SEVENZIP_EXECUTABLE)
      set(PACKAGE_TYPES "${PACKAGE_TYPES} + Self-Extracting EXE")
   endif()
   if(NOT KOTUKU_STATIC)
      set(PACKAGE_TYPES "${PACKAGE_TYPES} + NSIS installer")
   endif()

   message(STATUS "Windows packaging configured: ${PACKAGE_TYPES}")
   message(STATUS "Package name: ${CPACK_PACKAGE_FILE_NAME}")
endif()
