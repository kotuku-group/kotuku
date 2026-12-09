# Tiri LSP tooling

set(TIRI_LSP_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(TIRI_LSP_VSCODE_PLUGIN_DIR "${TIRI_LSP_DIR}/vscode_plugin")
set(TIRI_LSP_VSCODE_BUNDLE "${TIRI_LSP_VSCODE_PLUGIN_DIR}/dist/extension.js")
set(TIRI_LSP_VSCODE_VSIX "${TIRI_LSP_VSCODE_PLUGIN_DIR}/tiri-language-0.1.0.vsix")
set(TIRI_LSP_API_DOCS_ZIP "${TIRI_LSP_VSCODE_PLUGIN_DIR}/api-docs.zip")

# The VSIX packages the XML API documentation as api-docs.zip, which is created by the plugin's prepublish script.

file(GLOB_RECURSE TIRI_LSP_API_DOCS CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/docs/xml/modules/*.xml")

find_program(NPM_EXECUTABLE NAMES npm.cmd npm)

if (NPM_EXECUTABLE)
   set(TIRI_LSP_NPM_INSTALL_COMMAND install)
   set(TIRI_LSP_NPM_INSTALL_DEPENDS)
   if (EXISTS "${TIRI_LSP_VSCODE_PLUGIN_DIR}/package-lock.json")
      set(TIRI_LSP_NPM_INSTALL_COMMAND ci)
      list(APPEND TIRI_LSP_NPM_INSTALL_DEPENDS "${TIRI_LSP_VSCODE_PLUGIN_DIR}/package-lock.json")
   endif ()

   add_custom_command(
      OUTPUT "${TIRI_LSP_VSCODE_BUNDLE}"
      COMMAND "${NPM_EXECUTABLE}" ${TIRI_LSP_NPM_INSTALL_COMMAND}
      COMMAND "${NPM_EXECUTABLE}" run bundle
      WORKING_DIRECTORY "${TIRI_LSP_VSCODE_PLUGIN_DIR}"
      DEPENDS
         "${TIRI_LSP_VSCODE_PLUGIN_DIR}/extension.js"
         "${TIRI_LSP_VSCODE_PLUGIN_DIR}/language-configuration.json"
         "${TIRI_LSP_VSCODE_PLUGIN_DIR}/package.json"
         ${TIRI_LSP_NPM_INSTALL_DEPENDS}
         "${TIRI_LSP_VSCODE_PLUGIN_DIR}/syntaxes/tiri.tmLanguage.json"
      COMMENT "Building the Tiri VS Code plugin bundle with npm"
      VERBATIM)

   add_custom_target(tiri_lsp_vscode_plugin
      DEPENDS "${TIRI_LSP_VSCODE_BUNDLE}")

   add_custom_command(
      OUTPUT "${TIRI_LSP_VSCODE_VSIX}"
      BYPRODUCTS "${TIRI_LSP_API_DOCS_ZIP}"
      COMMAND "${NPM_EXECUTABLE}" exec --yes -- vsce package
      WORKING_DIRECTORY "${TIRI_LSP_VSCODE_PLUGIN_DIR}"
      DEPENDS
         tiri_lsp_vscode_plugin
         ${TIRI_LSP_API_DOCS}
         "${TIRI_LSP_VSCODE_PLUGIN_DIR}/.vscodeignore"
         "${TIRI_LSP_VSCODE_PLUGIN_DIR}/README.md"
         "${TIRI_LSP_VSCODE_PLUGIN_DIR}/images/tiri.png"
         "${TIRI_LSP_VSCODE_PLUGIN_DIR}/package.json"
      COMMENT "Packaging the Tiri VS Code plugin VSIX with npm"
      VERBATIM)

   add_custom_target(tiri_lsp_vscode_plugin_vsix
      DEPENDS "${TIRI_LSP_VSCODE_VSIX}")
else ()
   message(STATUS "npm was not found; Tiri VS Code plugin build targets will be unavailable.")
endif ()

if (KOTUKU_INSTALL)
   install (FILES "${TIRI_LSP_VSCODE_VSIX}" "${TIRI_LSP_API_DOCS_ZIP}"
      DESTINATION "${SHARE_TARGET}/tools/tiri_lsp"
      OPTIONAL)
endif ()

flute_test(tiri_lsp_definition "${TIRI_LSP_DIR}/tests/test_definition.tiri" LABELS suite_tiri_lsp)
flute_test(tiri_lsp_cache "${TIRI_LSP_DIR}/tests/test_cache.tiri" LABELS suite_tiri_lsp)
flute_test(tiri_lsp_document_symbols "${TIRI_LSP_DIR}/tests/test_document_symbols.tiri" LABELS suite_tiri_lsp)
flute_test(tiri_lsp_folding "${TIRI_LSP_DIR}/tests/test_folding.tiri" LABELS suite_tiri_lsp)
flute_test(tiri_lsp_hover "${TIRI_LSP_DIR}/tests/test_hover.tiri" LABELS suite_tiri_lsp)
flute_test(tiri_lsp_semantic_tokens "${TIRI_LSP_DIR}/tests/test_semantic_tokens.tiri" LABELS suite_tiri_lsp)
flute_test(tiri_lsp_signature_help "${TIRI_LSP_DIR}/tests/test_signature_help.tiri" LABELS suite_tiri_lsp)
flute_test(tiri_lsp_module_namespaces "${TIRI_LSP_DIR}/tests/test_module_namespaces.tiri" LABELS suite_tiri_lsp)
flute_test(tiri_lsp_protocol "${TIRI_LSP_DIR}/tests/test_protocol.tiri" LABELS suite_tiri_lsp)
