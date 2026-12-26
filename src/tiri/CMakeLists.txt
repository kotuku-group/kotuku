# This module integrates LuaJIT 2.1 with Kōtuku to provide the Tiri scripting language. The build
# process generates multiple header files through a multi-stage compilation process.
#
# SPECIAL FEATURES:
#  Enable LUAJIT_USE_SYSMALLOC temporarily if you need to figure out memory management and overflow issues.
#  Enable LUAJIT_USE_GDBJIT temporarily if debugging with GDB.
#  Enable UNIT_TESTS to include unit tests for non-release builds.  You will need to run test_unit_tests.tiri with
#    the --log-api option to view any output.
#
# GENERATED HEADERS OVERVIEW:
#
# From TDL files (Kōtuku Interface Definition Language):
#   include/kotuku/modules/tiri.h - Public API header for Tiri module
#
# From LuaJIT build process:
#   lj_bcdef.h     - Bytecode definitions (opcode metadata)
#   lj_ffdef.h     - Fast function definitions (C function bindings)
#   lj_libdef.h    - Library definitions (standard library metadata)
#   lj_recdef.h    - Recorder definitions (trace compiler metadata)
#   lj_folddef.h   - Folding definitions (constant folding rules)
#   buildvm_arch.h - Architecture-specific VM definitions
#   jit/vmdef.lua  - VM definitions for JIT runtime
#
# JIT BUILD STAGES:
#
# 1. Host Tool Compilation (tools that run during build):
#    - minilua: Minimal Lua interpreter for running dynasm
#    - buildvm: Code generator that produces headers and VM code
#
# 2. Architecture Detection:
#    - Preprocesses lj_arch.h to detect target architecture
#    - Determines platform-specific flags for dynasm
#
# 3. Code Generation:
#    - dynasm generates buildvm_arch.h from vm_*.dasc files
#    - buildvm generates bytecode/library/recorder definitions
#    - buildvm generates VM assembly or object code
#
# 4. Library Compilation:
#    - Links with generated VM code to create static library

set (MOD "tiri")
set (INC_MOD_TIRI TRUE PARENT_SCOPE)

# Enable unit tests for deep testing of non-release builds only.
# set (UNIT_TESTS ON)

# IDL processing for headers and documentation

idl_gen ("${MOD}.tdl" NAME ${MOD}_defs
   OUTPUT "${INCLUDE_OUTPUT}/modules/${MOD}.h"
   APPEND_IDL "module_def.cpp"
   ARGS "output-defs=module_def.cpp")

# We build libFFI as a release build in all situations because ASAN doesn't like Debug builds of libFFI.

set (FFI_PROJECT "libffi-3.5.2")
set (FFI_URL "https://github.com/libffi/libffi/archive/refs/tags/v3.5.2.tar.gz")
string(CONCAT FFI_HASH
   "4579932BECBE33B2CB3C7A6327A9B47FEE67F225EBB4677870ED4402BB7C186966A5B"
   "8645DC8A09128AF51DCBA27C23537E6A34567DBEA4E3DC3728CFB51E038")
set (FFI_INSTALL_DIR "${CMAKE_BINARY_DIR}/${FFI_PROJECT}")
set (FFI_CMAKE_WRAPPER "${CMAKE_CURRENT_SOURCE_DIR}/libffi-cmake")
set (FFI_WRAPPER_CMAKELISTS "${FFI_CMAKE_WRAPPER}/CMakeLists.txt")
set (FFI_WRAPPER_OPTIONS "${FFI_CMAKE_WRAPPER}/configure_options.cmake")
set (FFI_WRAPPER_CONFIG "${FFI_CMAKE_WRAPPER}/fficonfig.cmake.in")

if (MSVC)
   set (FFI_LINK "${FFI_INSTALL_DIR}/lib/libffi.lib")
else ()
   set (FFI_LINK "${FFI_INSTALL_DIR}/lib/liblibffi.a")
endif ()

ExternalProject_Add(${FFI_PROJECT}
   URL ${FFI_URL}
   URL_HASH SHA512=${FFI_HASH}
   DOWNLOAD_EXTRACT_TIMESTAMP TRUE
   PREFIX "${FFI_INSTALL_DIR}"
   PATCH_COMMAND
      ${CMAKE_COMMAND} -E copy_if_different "${FFI_WRAPPER_CMAKELISTS}" <SOURCE_DIR>/CMakeLists.txt
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${FFI_WRAPPER_OPTIONS}" <SOURCE_DIR>/configure_options.cmake
      COMMAND ${CMAKE_COMMAND} -E make_directory <SOURCE_DIR>/include
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${FFI_WRAPPER_CONFIG}" <SOURCE_DIR>/include/fficonfig.cmake.in
   LIST_SEPARATOR "|"
   CMAKE_CACHE_ARGS ${KOTUKU_EXTERNAL_TOOLCHAIN}
   CMAKE_ARGS
      -DCMAKE_BUILD_TYPE=Release
      -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>
   INSTALL_DIR "${FFI_INSTALL_DIR}"
   BUILD_BYPRODUCTS ${FFI_LINK}
   COMMENT "Compiling FFI library")

# JIT library custom build

set (JIT_SRC "${CMAKE_CURRENT_SOURCE_DIR}/jit/src")

# Define build directory for generated files (avoids polluting source tree)

set (JIT_BUILD_DIR "${CMAKE_CURRENT_BINARY_DIR}/jitlib-generated")
file(MAKE_DIRECTORY "${JIT_BUILD_DIR}")
file(MAKE_DIRECTORY "${JIT_BUILD_DIR}/jit")

# Generated header files

set (JIT_GENERATED_HEADERS
   "${JIT_BUILD_DIR}/lj_bcdef.h"
   "${JIT_BUILD_DIR}/lj_ffdef.h"
   "${JIT_BUILD_DIR}/lj_libdef.h"
   "${JIT_BUILD_DIR}/lj_recdef.h"
   "${JIT_BUILD_DIR}/lj_folddef.h"
)

set (JIT_VMDEF_LUA "${JIT_BUILD_DIR}/jit/vmdef.lua")
set (JIT_COMMON_DEFS PRV_METACLASS)
set (JIT_LAYOUT_HEADERS
   "${JIT_SRC}/runtime/lj_obj.h"
   "${JIT_SRC}/debug/lj_jit.h"
   "${JIT_SRC}/lj_dispatch.h"
)

set (JIT_KOTUKU_HEADER_DEPENDENCIES
   "${PROJECT_SOURCE_DIR}/include/kotuku/main.h"
   "${PROJECT_SOURCE_DIR}/include/kotuku/objects.h"
   "${PROJECT_SOURCE_DIR}/include/kotuku/system/types.h"
   "${INCLUDE_OUTPUT}/modules/core.h"
   "${INCLUDE_OUTPUT}/system/errors.h"
   "${INCLUDE_OUTPUT}/system/registry.h"
)

option(KOTUKU_PARSER_TRACE "Emit parser token and expectation traces" OFF)
option(INCLUDE_TIPS "Include the parser tips system for code analysis" ON)

if (KOTUKU_PARSER_TRACE)
   list(APPEND JIT_COMMON_DEFS KOTUKU_PARSER_TRACE)
endif ()

if (INCLUDE_TIPS)
   list(APPEND JIT_COMMON_DEFS INCLUDE_TIPS)
endif ()

if (UNIT_TESTS)
   list(APPEND JIT_COMMON_DEFS UNIT_TESTS)
endif ()

# Keep LUA_USE_ASSERT on the runtime targets only.  The host tools do not link lj_assert_fail().
set (JIT_NON_MSVC_DEFS LUAJIT_DISABLE_BUFFER ${JIT_COMMON_DEFS})
list (TRANSFORM JIT_NON_MSVC_DEFS PREPEND "-D")

if (WIN32)
   # Convert paths to forward slashes for safe use in C string literals.
   cmake_path (CONVERT "${CMAKE_BINARY_DIR}" TO_CMAKE_PATH_LIST LJ_PDB_BUILD_PATH NORMALIZE)
   cmake_path (CONVERT "${CMAKE_INSTALL_PREFIX}" TO_CMAKE_PATH_LIST LJ_PDB_INSTALL_PATH NORMALIZE)
endif ()

# Common host tool sources (used by both MSVC and non-MSVC builds)
set (JIT_HOST_DIR "${JIT_SRC}/host")
set (JIT_DYNASM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/jit/dynasm")
set (MINILUA_SRC "${JIT_HOST_DIR}/minilua.cpp")

# Library source files needed for buildvm header generation (used in both build paths)

set (LJLIB_C
   "${JIT_SRC}/lib/lib_base.cpp"
   "${JIT_SRC}/lib/lib_math.cpp"
   "${JIT_SRC}/lib/lib_bit.cpp"
   "${JIT_SRC}/lib/lib_string.cpp"
   "${JIT_SRC}/lib/lib_table.cpp"
   "${JIT_SRC}/lib/lib_range.cpp"
   "${JIT_SRC}/lib/lib_array.cpp"
   "${JIT_SRC}/lib/lib_object.cpp"
   "${JIT_SRC}/lib/lib_struct.cpp"
   "${JIT_SRC}/lib/lib_debug.cpp"
   "${JIT_SRC}/lib/lib_jit.cpp"
   "${JIT_SRC}/lib/lib_regex.cpp"
)

# Buildvm source files (used in both build paths)
set (BUILDVM_SOURCES
   "${JIT_HOST_DIR}/buildvm.cpp"
   "${JIT_HOST_DIR}/buildvm_asm.cpp"
   "${JIT_HOST_DIR}/buildvm_peobj.cpp"
   "${JIT_HOST_DIR}/buildvm_lib.cpp"
   "${JIT_HOST_DIR}/buildvm_fold.cpp"
)

set (JIT_INCLUDE_DIRS "${JIT_SRC}" "${JIT_BUILD_DIR}" "${JIT_SRC}/bytecode" "${JIT_SRC}/debug"
   "${JIT_SRC}/jit" "${JIT_SRC}/lib" "${JIT_SRC}/parser" "${JIT_SRC}/runtime")

# The Tiri module compiles the library, parser and array search sources directly.
file (GLOB JIT_CORE_SOURCES CONFIGURE_DEPENDS
   "${JIT_SRC}/debug/lj_*.cpp"
   "${JIT_SRC}/debug/try_except.cpp"
   "${JIT_SRC}/runtime/lj_*.cpp"
   "${JIT_SRC}/lj_*.cpp")
list (FILTER JIT_CORE_SOURCES EXCLUDE REGEX "/(lj_parse|lj_lex|lj_array_search)\\.cpp$")

# Platform-specific math library (empty on Windows, -lm on Unix)
if (WIN32)
   set(JIT_MATH_LIB "")
else ()
   set(JIT_MATH_LIB "-lm")
endif ()

if (MSVC)
   # JIT build for MSVC - separated into code generation and library compilation
   # Code generation creates headers and lj_vm.obj using the host tools.

   set (JIT_VM_OBJ "${JIT_BUILD_DIR}/lj_vm.obj")

   set_source_files_properties("${JIT_SRC}/runtime/lj_bulk_avx2.cpp" PROPERTIES COMPILE_OPTIONS "/arch:AVX2")

   # Platform-specific paths
   set (MINILUA_TARGET "${JIT_BUILD_DIR}/minilua.exe")
   set (BUILDVM_TARGET "${JIT_BUILD_DIR}/buildvm.exe")
   set (BUILDVM_ARCH_H "${JIT_BUILD_DIR}/buildvm_arch.h")

   # Enforce 64-bit only architecture
   if (NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
      message(FATAL_ERROR "Tiri requires a 64-bit build environment. 32-bit support has been removed.")
   endif()

   set (JIT_DASC "${JIT_SRC}/jit/vm_x64.dasc")
   set (JIT_DASMFLAGS -D WIN -D JIT)
   set (JIT_ARCH "x64")

   # Build minilua host tool
   add_custom_command(
      OUTPUT ${MINILUA_TARGET}
      COMMAND ${CMAKE_CXX_COMPILER} /nologo /c /W3 /D_CRT_SECURE_NO_DEPRECATE /std:c++20
         /Fo${JIT_BUILD_DIR}/minilua.obj
         ${MINILUA_SRC}
      COMMAND ${CMAKE_LINKER} /nologo /out:${MINILUA_TARGET}
         ${JIT_BUILD_DIR}/minilua.obj
      DEPENDS ${MINILUA_SRC}
      WORKING_DIRECTORY "${JIT_SRC}"
      COMMENT "Building minilua host tool for ${JIT_ARCH}"
      VERBATIM
   )

   # Generate buildvm_arch.h using dynasm
   add_custom_command(
      OUTPUT ${BUILDVM_ARCH_H}
      COMMAND ${MINILUA_TARGET} ${JIT_DYNASM_DIR}/dynasm.lua -LN ${JIT_DASMFLAGS} -o ${BUILDVM_ARCH_H} ${JIT_DASC}
      DEPENDS ${MINILUA_TARGET} "${JIT_DYNASM_DIR}/dynasm.lua" ${JIT_DASC} "${JIT_SRC}/lj_arch.h"
      WORKING_DIRECTORY "${JIT_SRC}"
      COMMENT "Generating buildvm_arch.h via dynasm for ${JIT_ARCH}"
      VERBATIM
   )

   # Build buildvm host tool
   # Note: lj_obj.h contains MMDEF which defines metamethod tables used by buildvm
   add_custom_command(
      OUTPUT ${BUILDVM_TARGET}
      COMMAND ${CMAKE_CXX_COMPILER} /nologo /c /W3 /std:c++20
         /D_CRT_SECURE_NO_DEPRECATE
         /I${JIT_SRC} /I${JIT_DYNASM_DIR} /I${JIT_BUILD_DIR} /I${JIT_SRC}/bytecode
         /I${JIT_SRC}/debug /I${JIT_SRC}/lib /I${JIT_SRC}/parser /I${JIT_SRC}/runtime
         /I${PROJECT_SOURCE_DIR}/include /I${CMAKE_BINARY_DIR}
         ${BUILDVM_SOURCES}
      COMMAND ${CMAKE_LINKER} /nologo /out:${BUILDVM_TARGET}
         ${JIT_BUILD_DIR}/buildvm.obj
         ${JIT_BUILD_DIR}/buildvm_asm.obj
         ${JIT_BUILD_DIR}/buildvm_peobj.obj
         ${JIT_BUILD_DIR}/buildvm_lib.obj
         ${JIT_BUILD_DIR}/buildvm_fold.obj
      DEPENDS ${BUILDVM_SOURCES} ${BUILDVM_ARCH_H} ${JIT_LAYOUT_HEADERS}
         "${JIT_SRC}/lj_ircall.h" ${JIT_KOTUKU_HEADER_DEPENDENCIES}
      WORKING_DIRECTORY "${JIT_BUILD_DIR}"
      COMMENT "Building buildvm host tool for ${JIT_ARCH}"
      VERBATIM
   )

   # Generate headers and VM object file using buildvm.  The layout header dependency ensures VM offsets are
   # regenerated when GG_State or jit_State changes.
   add_custom_command(
      OUTPUT ${JIT_GENERATED_HEADERS} ${JIT_VM_OBJ} ${JIT_VMDEF_LUA}
      COMMAND ${BUILDVM_TARGET} -m peobj -o ${JIT_VM_OBJ}
      COMMAND ${BUILDVM_TARGET} -m bcdef -o ${JIT_BUILD_DIR}/lj_bcdef.h ${LJLIB_C}
      COMMAND ${BUILDVM_TARGET} -m ffdef -o ${JIT_BUILD_DIR}/lj_ffdef.h ${LJLIB_C}
      COMMAND ${BUILDVM_TARGET} -m libdef -o ${JIT_BUILD_DIR}/lj_libdef.h ${LJLIB_C}
      COMMAND ${BUILDVM_TARGET} -m recdef -o ${JIT_BUILD_DIR}/lj_recdef.h ${LJLIB_C}
      COMMAND ${BUILDVM_TARGET} -m folddef -o ${JIT_BUILD_DIR}/lj_folddef.h ${JIT_SRC}/lj_opt_fold.cpp
      COMMAND ${BUILDVM_TARGET} -m vmdef -o ${JIT_VMDEF_LUA} ${LJLIB_C}
      DEPENDS ${BUILDVM_TARGET} ${LJLIB_C} "${JIT_SRC}/lj_opt_fold.cpp" ${JIT_LAYOUT_HEADERS}
      WORKING_DIRECTORY "${JIT_SRC}"
      COMMENT "Generating JIT headers and VM object for ${JIT_ARCH}"
      VERBATIM
   )

   add_custom_target(jit_codegen DEPENDS ${JIT_GENERATED_HEADERS} ${JIT_VM_OBJ})

   # Create JIT static library
   add_library(jit_lib STATIC ${JIT_CORE_SOURCES} ${JIT_VM_OBJ})

   set_target_properties(jit_lib PROPERTIES
      OUTPUT_NAME "lua51"
      ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/jit/lib"
   )
   target_compile_definitions(jit_lib PRIVATE
      ${JIT_COMMON_DEFS}
      _CRT_SECURE_NO_DEPRECATE
      $<$<CONFIG:Debug>:LUA_USE_ASSERT>
      LJ_PDB_BUILD_DIR="${LJ_PDB_BUILD_PATH}"
      LJ_PDB_INSTALL_DIR="${LJ_PDB_INSTALL_PATH}")

   # Disable specific warnings from JIT and disable GS security checks for performance
   # /MP enables multi-processor compilation for parallel builds within this target
   target_compile_options(jit_lib PRIVATE /MP /wd4244 /wd5287 /GS-)

else ()
   if (WIN32)
      set (JIT_VM_OBJ "${JIT_BUILD_DIR}/lj_vm.obj")
   else ()
      set (JIT_VM_S "${JIT_BUILD_DIR}/lj_vm.S")
      set (JIT_VM_OBJ "${JIT_BUILD_DIR}/lj_vm.o")
   endif ()

   set (BUILDVM_ARCH_H "${JIT_BUILD_DIR}/buildvm_arch.h")

   # Both host generators run at build time.  Keep them optimised even in Debug and FastBuild.
   add_executable (minilua "${MINILUA_SRC}")
   add_executable (buildvm ${BUILDVM_SOURCES} "${BUILDVM_ARCH_H}")
   foreach (tool minilua buildvm)
      set_target_properties (${tool} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${JIT_BUILD_DIR}")
      target_compile_options (${tool} PRIVATE -O2)
      target_link_libraries (${tool} PRIVATE ${JIT_MATH_LIB})
   endforeach ()
   target_include_directories (buildvm PRIVATE ${JIT_INCLUDE_DIRS})
   target_compile_definitions (buildvm PRIVATE ${JIT_COMMON_DEFS} LUAJIT_DISABLE_BUFFER)
   target_compile_options (buildvm PRIVATE -Wno-invalid-offsetof)
   add_generated_header_dependencies (buildvm core_defs)

   # Enforce 64-bit only architecture
   if (NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
      message(FATAL_ERROR "Tiri requires a 64-bit build environment. 32-bit support has been removed.")
   endif()

   # Determine target architecture using CMake built-in variables
   # Normalize to lowercase for case-insensitive matching (Windows/cross-toolchains use uppercase)

   string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" JIT_SYSTEM_PROCESSOR_LOWER)

   if (JIT_SYSTEM_PROCESSOR_LOWER MATCHES "^(aarch64|arm64|arm)")
      set (JIT_TARGET_ARCH "arm64")
   elseif (JIT_SYSTEM_PROCESSOR_LOWER MATCHES "^(powerpc|ppc)")
      set (JIT_TARGET_ARCH "ppc")
   else()
      # Default to x64 for other architectures (all now require 64-bit)
      set (JIT_TARGET_ARCH "x64")
   endif ()

   # Generate buildvm_arch.h using dynasm
   # Use the detected architecture to select the appropriate .dasc file
   # Extract architecture flags from lj_arch.h preprocessing to pass to dynasm

   set (DYNASM_SCRIPT "${JIT_BUILD_DIR}/run_dynasm.cmake")

   # Create test_arch.c for preprocessing
   if (NOT EXISTS "${JIT_BUILD_DIR}/test_arch.c")
      file(WRITE "${JIT_BUILD_DIR}/test_arch.c" "#include <lj_arch.h>\n")
   endif ()

   # Write the dynasm runner script.  file(CONFIGURE) only touches the file when its content changes; file(WRITE) would
   # refresh the timestamp on every reconfigure and force dynasm, buildvm and the entire Tiri library to rebuild.

   string(CONCAT DYNASM_SCRIPT_CONTENT
         "# Use architecture determined by CMake\n"
         "set(ARCH \"${JIT_TARGET_ARCH}\")\n"
         "set(DASM_DASC \"${JIT_SRC}/jit/vm_\${ARCH}.dasc\")\n"
         "if(NOT EXISTS \"\${DASM_DASC}\")\n"
         "   message(FATAL_ERROR \"Architecture file \${DASM_DASC} not found\")\n"
         "endif()\n"
         "# Detect architecture flags by preprocessing lj_arch.h\n"
         "execute_process(\n"
         "   COMMAND \"${CMAKE_CXX_COMPILER}\" ${JIT_NON_MSVC_DEFS} \"-I${JIT_SRC}\" -E -dM\n"
         "      \"${JIT_BUILD_DIR}/test_arch.c\"\n"
         "   WORKING_DIRECTORY \"${JIT_SRC}\"\n"
         "   OUTPUT_VARIABLE ARCH_DEFS\n"
         "   OUTPUT_STRIP_TRAILING_WHITESPACE\n"
         "   ERROR_QUIET\n"
         ")\n"
         "# Build DASM_AFLAGS based on detected defines\n"
         "set(DASM_AFLAGS \"\")\n"
         "if(ARCH_DEFS MATCHES \"LJ_LE 1\")\n"
         "   list(APPEND DASM_AFLAGS \"-D\" \"ENDIAN_LE\")\n"
         "else()\n"
         "   list(APPEND DASM_AFLAGS \"-D\" \"ENDIAN_BE\")\n"
         "endif()\n"
         "list(APPEND DASM_AFLAGS \"-D\" \"JIT\")\n"
         "if(ARCH_DEFS MATCHES \"LJ_DUALNUM 1\")\n"
         "   list(APPEND DASM_AFLAGS \"-D\" \"DUALNUM\")\n"
         "endif()\n"
         "if(ARCH_DEFS MATCHES \"LJ_ARCH_HASFPU 1\")\n"
         "   list(APPEND DASM_AFLAGS \"-D\" \"FPU\")\n"
         "endif()\n"
         "if(NOT ARCH_DEFS MATCHES \"LJ_ABI_SOFTFP 1\")\n"
         "   list(APPEND DASM_AFLAGS \"-D\" \"HFABI\")\n"
         "endif()\n"
         "if(ARCH_DEFS MATCHES \"LJ_NO_UNWIND 1\")\n"
         "   list(APPEND DASM_AFLAGS \"-D\" \"NO_UNWIND\")\n"
         "endif()\n"
         "if(WIN32)\n"
         "   list(APPEND DASM_AFLAGS \"-D\" \"WIN\")\n"
         "endif()\n"
         "if(ARCH_DEFS MATCHES \"LJ_ARCH_VERSION ([0-9]+)\")\n"
         "   list(APPEND DASM_AFLAGS \"-D\" \"VER=\${CMAKE_MATCH_1}\")\n"
         "endif()\n"
         "# Platform-specific flags\n"
         "# iOS flag for ARM platforms\n"
         "if(ARCH_DEFS MATCHES \"__APPLE__\" AND ARCH_DEFS MATCHES \"LJ_ARCH_ARM\")\n"
         "   list(APPEND DASM_AFLAGS \"-D\" \"IOS\")\n"
         "endif()\n"
         "# SQRT, ROUND, and GPR64 flags for PowerPC\n"
         "if(ARCH_DEFS MATCHES \"LJ_ARCH_PPC 1\")\n"
         "   list(APPEND DASM_AFLAGS \"-D\" \"SQRT\")\n"
         "   list(APPEND DASM_AFLAGS \"-D\" \"ROUND\")\n"
         "   if(ARCH_DEFS MATCHES \"LJ_ARCH_PPC64 1\")\n"
         "      list(APPEND DASM_AFLAGS \"-D\" \"GPR64\")\n"
         "   endif()\n"
         "endif()\n"
         "# Run dynasm\n"
         "execute_process(\n"
         "   COMMAND \${EMULATOR} \"\${MINILUA_TARGET}\" \"${JIT_DYNASM_DIR}/dynasm.lua\""
         "      \${DASM_AFLAGS} -o \"${BUILDVM_ARCH_H}\" \"\${DASM_DASC}\"\n"
         "   WORKING_DIRECTORY \"${JIT_SRC}\"\n"
         "   RESULT_VARIABLE DYNASM_RESULT\n"
         "   OUTPUT_QUIET ERROR_QUIET\n"
         ")\n"
         "if(DYNASM_RESULT)\n"
         "   message(FATAL_ERROR \"Dynasm failed with exit code \${DYNASM_RESULT}\")\n"
         "endif()\n"
      )

   file(CONFIGURE OUTPUT ${DYNASM_SCRIPT} CONTENT "${DYNASM_SCRIPT_CONTENT}" @ONLY NEWLINE_STYLE UNIX)

   add_custom_command(
      OUTPUT ${BUILDVM_ARCH_H}
      COMMAND ${CMAKE_COMMAND} -E env "TARGET_GENDIR=${JIT_BUILD_DIR}" ${CMAKE_COMMAND}
         "-DMINILUA_TARGET=$<TARGET_FILE:minilua>" "-DEMULATOR=${CMAKE_CROSSCOMPILING_EMULATOR}" -P ${DYNASM_SCRIPT}
      DEPENDS minilua ${JIT_DYNASM_DIR}/dynasm.lua ${DYNASM_SCRIPT}
         "${JIT_SRC}/lj_arch.h" "${JIT_SRC}/lua.h" "${JIT_SRC}/luaconf.h"
         "${JIT_SRC}/jit/vm_x64.dasc" "${JIT_SRC}/jit/vm_arm64.dasc" "${JIT_SRC}/jit/vm_ppc.dasc" "${JIT_BUILD_DIR}/test_arch.c"
      COMMENT "Generating buildvm_arch.h via dynasm"
      VERBATIM
   )

   # Generate headers and VM file using buildvm
   # Windows (MinGW) uses peobj to generate .obj directly like MSVC
   # Unix uses elfasm to generate .S assembly source that gets compiled later
   # The layout header dependency ensures VM offsets are regenerated when GG_State or jit_State changes.

   # Set platform-specific VM generation parameters

   if (WIN32)
      # MinGW: Generate PE object file directly (no assembly step needed)
      set(JIT_VM_OUTPUT ${JIT_VM_OBJ})
      set(JIT_VM_MODE "peobj")
      set(JIT_VM_COMMENT "Generating JIT headers and VM object via buildvm")
   else ()
      # Unix: Generate assembly source for later compilation
      set(JIT_VM_OUTPUT ${JIT_VM_S})
      set(JIT_VM_MODE "elfasm")
      set(JIT_VM_COMMENT "Generating JIT headers and VM assembly via buildvm")
   endif ()

   set (BUILDVM_COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} "$<TARGET_FILE:buildvm>")
   set (JIT_LIB_GENERATORS bcdef ffdef libdef recdef)
   foreach (JIT_GENERATOR ${JIT_LIB_GENERATORS})
      set (JIT_GENERATOR_OUTPUT "${JIT_BUILD_DIR}/lj_${JIT_GENERATOR}.h")
      add_custom_command(
         OUTPUT ${JIT_GENERATOR_OUTPUT}
         COMMAND ${BUILDVM_COMMAND} -m ${JIT_GENERATOR} -o ${JIT_GENERATOR_OUTPUT} ${LJLIB_C}
         DEPENDS buildvm ${LJLIB_C}
         WORKING_DIRECTORY ${JIT_SRC}
         COMMENT "Generating lj_${JIT_GENERATOR}.h"
         VERBATIM
      )
   endforeach ()

   add_custom_command(
      OUTPUT "${JIT_BUILD_DIR}/lj_folddef.h"
      COMMAND ${BUILDVM_COMMAND} -m folddef -o "${JIT_BUILD_DIR}/lj_folddef.h" "${JIT_SRC}/lj_opt_fold.cpp"
      DEPENDS buildvm "${JIT_SRC}/lj_opt_fold.cpp"
      WORKING_DIRECTORY ${JIT_SRC}
      COMMENT "Generating lj_folddef.h"
      VERBATIM
   )

   add_custom_command(
      OUTPUT ${JIT_VMDEF_LUA}
      COMMAND ${BUILDVM_COMMAND} -m vmdef -o ${JIT_VMDEF_LUA} ${LJLIB_C}
      DEPENDS buildvm ${LJLIB_C}
      WORKING_DIRECTORY ${JIT_SRC}
      COMMENT "Generating jit/vmdef.lua"
      VERBATIM
   )

   add_custom_command(
      OUTPUT ${JIT_VM_OUTPUT}
      COMMAND ${BUILDVM_COMMAND} -m ${JIT_VM_MODE} -o ${JIT_VM_OUTPUT}
      DEPENDS buildvm ${JIT_LAYOUT_HEADERS}
      WORKING_DIRECTORY ${JIT_SRC}
      COMMENT ${JIT_VM_COMMENT}
      VERBATIM
   )

   add_custom_target (jit_codegen DEPENDS ${JIT_GENERATED_HEADERS} ${JIT_VM_OUTPUT} ${JIT_VMDEF_LUA})

   if (NOT WIN32)
      # Only the generated assembly needs a custom compiler invocation.
      add_custom_command (
         OUTPUT "${JIT_VM_OBJ}"
         COMMAND "${CMAKE_CXX_COMPILER}" -fPIC -funwind-tables -DLUAJIT_UNWIND_EXTERNAL
            ${JIT_NON_MSVC_DEFS} "$<$<CONFIG:Debug>:-DLUA_USE_ASSERT>"
            "$<$<CONFIG:Debug,RelWithDebInfo>:-g>"
            -c "${JIT_VM_S}" -o "${JIT_VM_OBJ}"
         DEPENDS "${JIT_VM_S}"
         COMMAND_EXPAND_LISTS
         COMMENT "Compiling JIT VM assembly"
         VERBATIM)
   endif ()

   add_library (jit_lib STATIC ${JIT_CORE_SOURCES} "${JIT_VM_OBJ}")
   set_target_properties (jit_lib PROPERTIES OUTPUT_NAME jitlib POSITION_INDEPENDENT_CODE ON
      ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/jit/lib")
   target_compile_options (jit_lib PRIVATE -funwind-tables -Wno-invalid-offsetof -Wno-trigraphs
      "$<$<CONFIG:Debug,RelWithDebInfo>:-fno-omit-frame-pointer>"
      "$<$<CONFIG:Release,MinSizeRel>:-fomit-frame-pointer>")
   target_compile_definitions (jit_lib PRIVATE ${JIT_COMMON_DEFS} LUAJIT_DISABLE_BUFFER LUAJIT_UNWIND_EXTERNAL
      LUA_ROOT="${CMAKE_INSTALL_PREFIX}" "$<$<CONFIG:Debug>:LUA_USE_ASSERT>")
   if (WIN32)
      target_compile_definitions (jit_lib PRIVATE LJ_PDB_BUILD_DIR="${LJ_PDB_BUILD_PATH}"
         LJ_PDB_INSTALL_DIR="${LJ_PDB_INSTALL_PATH}")
   endif ()
   if (JIT_TARGET_ARCH STREQUAL "x64")
      set_source_files_properties ("${JIT_SRC}/runtime/lj_bulk_avx2.cpp" PROPERTIES COMPILE_OPTIONS -mavx2)
   endif ()
endif ()

target_include_directories (jit_lib PRIVATE ${JIT_INCLUDE_DIRS})
add_dependencies (jit_lib jit_codegen)
add_custom_target (jitlib DEPENDS jit_lib)

add_library (jit_interface INTERFACE)
target_include_directories (jit_interface INTERFACE "${JIT_SRC}")
target_compile_definitions (jit_interface INTERFACE ${JIT_COMMON_DEFS})

# Tiri library build

add_library (${MOD})

set_module_defaults (${MOD} "Fl")

# Export the ModHeader symbol only.

if (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT KOTUKU_STATIC)
   target_link_options (${MOD} PRIVATE
      "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/exports.map")
   set_property (TARGET ${MOD} APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/exports.map")
endif ()

add_dependencies (${MOD} ${FFI_PROJECT} jit_codegen git_version_refresh)

if (BUILD_DEFS)
   add_dependencies (jit_codegen core_defs)
   add_dependencies (jit_lib core_defs)
endif ()

set (TIRI_SOURCES "${MOD}.cpp" "bytecode_storage.cpp" "packaging/cache_manifest.cpp" "packaging/package_identity.cpp"
   "packaging/package_resolver.cpp"
   "packaging/version_constraints.cpp"
   "packaging/import_module_format.cpp" "packaging/import_module_bundle.cpp"
   "packaging/import_module_cache.cpp"
   "tiri_module.cpp"
   "tiri_async.cpp" "tiri_struct.cpp"
   "tiri_processing.cpp"
   "tiri_functions.cpp" "tiri_regex.cpp" "tiri_colour.cpp"
   "tiri_io.cpp" "tiri_class.cpp"
   "${JIT_SRC}/lib/lib.cpp"
   "${JIT_SRC}/lib/load.cpp"
   "${JIT_SRC}/lib/lib_aux.cpp"
   "${JIT_SRC}/lib/lib_array.cpp"
   "${JIT_SRC}/lib/lib_base.cpp"
   "${JIT_SRC}/lib/lib_bit.cpp"
   "${JIT_SRC}/lib/lib_debug.cpp"
   "${JIT_SRC}/lib/lib_init.cpp"
   "${JIT_SRC}/lib/lib_jit.cpp"
   "${JIT_SRC}/lib/lib_math.cpp"
   "${JIT_SRC}/lib/lib_object.cpp"
   "${JIT_SRC}/lib/lib_struct.cpp"
   "${JIT_SRC}/lib/lib_range.cpp"
   "${JIT_SRC}/lib/lib_regex.cpp"
   "${JIT_SRC}/lib/lib_string.cpp"
   "${JIT_SRC}/lib/lib_table.cpp"
   "${JIT_SRC}/runtime/lj_array_search.cpp"
   "${JIT_SRC}/runtime/import_module_graph.cpp"
   "${JIT_SRC}/runtime/import_module_state.cpp"
   "${JIT_SRC}/bytecode/lj_bc.cpp"
   "${JIT_SRC}/bytecode/lj_bcread.cpp"
   "${JIT_SRC}/bytecode/lj_bcwrite.cpp"
   "${JIT_SRC}/debug/dump_bytecode.cpp"
   "${JIT_SRC}/debug/filesource.cpp"
   "${JIT_SRC}/parser/parser.cpp"
   "${JIT_SRC}/parser/import_interface.cpp"
   "${JIT_SRC}/parser/lexer.cpp"
   "${TIRI_BUILD_IDENTITY_CPP}")

if (INCLUDE_TIPS)
   list (APPEND TIRI_SOURCES "${JIT_SRC}/parser/parser_tips.cpp")
endif ()

if (UNIT_TESTS)
   list (APPEND TIRI_SOURCES "${JIT_SRC}/parser/parser_unit_tests.cpp")
   list (APPEND TIRI_SOURCES "tests/unit_cache_manifest.cpp")
   list (APPEND TIRI_SOURCES "tests/unit_import_module_format.cpp")
   list (APPEND TIRI_SOURCES "tests/unit_import_module_cache.cpp")
   list (APPEND TIRI_SOURCES "tests/unit_module_marshalling.cpp")
   list (APPEND TIRI_SOURCES "tests/unit_set_variable.cpp")
   list (APPEND TIRI_SOURCES "tests/unit_bytecode_files.cpp")
   list (APPEND TIRI_SOURCES "tests/unit_version_constraints.cpp")
   list (APPEND TIRI_SOURCES "tests/unit_package_resolver.cpp")
   list (APPEND TIRI_SOURCES "${JIT_SRC}/runtime/unit_test_indexing.cpp")
   list (APPEND TIRI_SOURCES "${JIT_SRC}/runtime/unit_test_vm_asm.cpp")
   list (APPEND TIRI_SOURCES "${JIT_SRC}/runtime/unit_tests_arrays.cpp")
   list (APPEND TIRI_SOURCES "${JIT_SRC}/runtime/unit_tests_allocator.cpp")
   list (APPEND TIRI_SOURCES "${JIT_SRC}/runtime/unit_tests_gc.cpp")
   list (APPEND TIRI_SOURCES "${JIT_SRC}/jit/jit_unit_tests.cpp")

   # Add MASM assembly file for register capture on MSVC x64
   if (MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8)
      enable_language(ASM_MASM)
      list (APPEND TIRI_SOURCES "${JIT_SRC}/runtime/register_capture_x64.asm")
   endif ()
endif ()

if (NOT DISABLE_DISPLAY)
   list (APPEND TIRI_SOURCES "tiri_input.cpp")
endif ()

# Source-specific PRV_TIRI, LUA_CORE and LUA_LIB definitions must precede the module and VM headers.
if (KOTUKU_PCH)
   target_precompile_headers (${MOD} PRIVATE
      "$<$<COMPILE_LANGUAGE:CXX>:<kotuku/strings.hpp$<ANGLE-R>>"
      "$<$<COMPILE_LANGUAGE:CXX>:<ankerl/unordered_dense.h$<ANGLE-R>>"
      "$<$<COMPILE_LANGUAGE:CXX>:<format$<ANGLE-R>>"
      "$<$<COMPILE_LANGUAGE:CXX>:<memory$<ANGLE-R>>"
      "$<$<COMPILE_LANGUAGE:CXX>:<unordered_map$<ANGLE-R>>"
      "$<$<COMPILE_LANGUAGE:CXX>:<unordered_set$<ANGLE-R>>")
   set_source_files_properties ("${TIRI_BUILD_IDENTITY_CPP}" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
endif ()

target_sources (${MOD} PRIVATE ${TIRI_SOURCES})

target_include_directories (${MOD} PRIVATE
   "${JIT_SRC}/bytecode"
   "${JIT_SRC}/debug"
   "${JIT_SRC}/jit"
   "${JIT_SRC}/lib"
   "${JIT_SRC}/parser"
   "${JIT_SRC}/runtime"
   "${CMAKE_CURRENT_SOURCE_DIR}"
   "${JIT_BUILD_DIR}"
   "${FFI_INSTALL_DIR}/include")

target_link_libraries (${MOD} PRIVATE
   jit_interface
   ${FFI_LINK}
   jit_lib
   ${MATH_LINK}) # The link order matters, math must come last

if (WIN32 AND NOT MSVC)
   target_link_libraries(${MOD} PRIVATE dbghelp)
endif ()

target_compile_definitions(${MOD} PRIVATE
   PRV_METACLASS
   FFI_STATIC_BUILD
   JIT_DISABLE_BUFFER
   $<$<CONFIG:Debug>:LUA_USE_ASSERT>)

if (MSVC)
   # parser.cpp is an amalgamation unit that exceeds the standard COFF section limit in Debug builds.  Keep MSVC
   # options scoped to C++ so that the register-capture MASM source does not receive them.
   target_compile_options(${MOD} PRIVATE
      "$<$<COMPILE_LANGUAGE:CXX>:/MP>"
      "$<$<COMPILE_LANGUAGE:CXX>:/bigobj>")
else ()
   # Suppress offsetof warnings for non-standard-layout types (lua_State, GG_State contain C++ members)
   target_compile_options(${MOD} PRIVATE -Wno-invalid-offsetof)
endif ()

if (UNIT_TESTS)
   target_compile_definitions(${MOD} PRIVATE
      UNIT_TESTS
      TIRI_PACKAGE_TEST_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/package_fixtures/")
endif ()

if (DISABLE_DISPLAY)
   target_compile_definitions (${MOD} PRIVATE DISABLE_DISPLAY)
endif ()

if (DISABLE_VECTOR)
   target_compile_definitions (${MOD} PRIVATE DISABLE_VECTOR)
endif ()

# Register Flute tests

set (TIRI_TESTS
   defer debuglog io filesearch object regex struct async async_actions async_wait xml strings math array array_any array_manip
   array_element_validation array_view
   array_functional array_typed_syntax recursive_array_types bitshift bitwise has_operator approx if_empty if_empty_guard
   presence blank ternary table stress unit_tests bytecode_files bytecode_jit_eligibility
   weak_bindings jitoptions fstring const const_optimisation import_scope unicode ellipsis safe_nav close
   type_annotations type_fixing
   type_inference jit jit_uclo jit_fnew jit_stack_stores jit_arrays jit_objects jit_try_regex pipe for_each
   arrow_functions
   result_filter thunks deferred_expr shadow_assert ranges contains bare_iteration compiler_intrinsics
   annotations ordinary_annotation package_annotation dependencies_annotation no_discard
   locality anonymous_for key_values debug_filesources compound choose_from enum flow
   table_slice table_merge table_clone options type_name library_namespaces
   try_except checkall import versioned_import package_index_import include_list processing metatables with thunk_table_index debug
   malformed_syntax numeric_limits return_types url tips tempus
   comparison_chaining reserved_keywords compile_if_import overflow protected_globals constant_shadowing config_library
   module_namespaces module_result_contracts builtin_methods
   object_pinning import_type_analysis global_types type_contracts type_tests thunk_contract_argument type_signature_dumps
   type_guided_emission type_guided_jit_signatures
   context_access contextual_member_calls contextual_designation context_blocks context_materialisation
   gc_lifecycle
   metamethod_context_dispatch stack_growth function_callback_context function_context_binding
   callback_results setter_error_registers field_assignment_blocks mixed_assignment
)

set (TIRI_NETWORK_TESTS builtin_methods module_result_contracts)
set (TIRI_GRAPHICS_TESTS
   array_view async_actions function_context_binding jit_objects module_namespaces module_result_contracts object
   struct type_tests)
set (TIRI_XML_TESTS processing struct)

foreach (TEST_NAME ${TIRI_TESTS})
   set (TEST_SUITES)
   if (TEST_NAME IN_LIST TIRI_NETWORK_TESTS)
      list (APPEND TEST_SUITES suite_network)
   endif ()
   if (TEST_NAME IN_LIST TIRI_GRAPHICS_TESTS)
      list (APPEND TEST_SUITES suite_graphics)
   endif ()
   if (TEST_NAME IN_LIST TIRI_XML_TESTS)
      list (APPEND TEST_SUITES suite_xml)
   endif ()
   flute_test(tiri_${TEST_NAME} "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_${TEST_NAME}.tiri" LABELS ${TEST_SUITES})
endforeach ()
