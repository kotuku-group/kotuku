# Called by git_version_refresh.  Both outputs must describe the same checkout.

if (GIT_EXECUTABLE AND EXISTS "${SRC_DIR}/.git")
   execute_process(
      COMMAND "${GIT_EXECUTABLE}" rev-parse --short HEAD
      WORKING_DIRECTORY "${SRC_DIR}"
      OUTPUT_VARIABLE GIT_COMMIT_HASH
      OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET
   )
   execute_process(
      COMMAND "${GIT_EXECUTABLE}" rev-parse --abbrev-ref HEAD
      WORKING_DIRECTORY "${SRC_DIR}"
      OUTPUT_VARIABLE GIT_BRANCH
      OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET
   )
endif ()

if (NOT GIT_COMMIT_HASH)
   set(GIT_COMMIT_HASH "unknown")
endif ()
if (NOT GIT_BRANCH)
   set(GIT_BRANCH "unknown")
endif ()

# configure_file() only rewrites the output when its content changes, so this is
# a no-op (and triggers no recompilation) when the git state is unchanged.
configure_file("${SRC_DIR}/src/origo/version.h.in" "${VERSION_OUT}" @ONLY)
configure_file("${SRC_DIR}/src/tiri/tiri_build_identity.cpp.in" "${IDENTITY_OUT}" @ONLY)
