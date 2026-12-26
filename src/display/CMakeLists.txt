# Display module

set (MOD "display")
set (INC_MOD_DISPLAY TRUE PARENT_SCOPE)

set (FUNCTIONS # Full paths are required for add_custom_command() dependencies to work correctly
   "${CMAKE_CURRENT_SOURCE_DIR}/display.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/lib_bitmap.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/lib_display.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/lib_cursor.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/lib_input.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/lib_keyboard.cpp")

set (DISPLAY_DRIVERS
   "${CMAKE_CURRENT_SOURCE_DIR}/driver/headless.cpp")

set (CLASSES
   "${CMAKE_CURRENT_SOURCE_DIR}/class_bitmap.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/class_display.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/class_clipboard.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/class_controller.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/class_pointer.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/class_surface/class_surface.cpp")

set (DISPLAY_DEFS # Full paths are required for add_custom_command() dependencies to work correctly
   "${CMAKE_CURRENT_SOURCE_DIR}/class_bitmap_def.c"
   "${CMAKE_CURRENT_SOURCE_DIR}/class_clipboard_def.c"
   "${CMAKE_CURRENT_SOURCE_DIR}/class_controller_def.c"
   "${CMAKE_CURRENT_SOURCE_DIR}/class_display_def.c"
   "${CMAKE_CURRENT_SOURCE_DIR}/class_pointer_def.c"
   "${CMAKE_CURRENT_SOURCE_DIR}/class_surface/surface_def.c")

if (KOTUKU_DEFS_AVAILABLE) # Customised idl_c() equivalent, this is for defining the output from the TDL file
   set (DISPLAY_STAMP "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/display_defs.stamp")
   set (DISPLAY_OUTPUTS
      ${DISPLAY_DEFS}
      "${DOCS}/modules/display.xml"
      "${DOCS}/modules/classes/bitmap.xml"
      "${DOCS}/modules/classes/clipboard.xml"
      "${DOCS}/modules/classes/controller.xml"
      "${DOCS}/modules/classes/display.xml"
      "${DOCS}/modules/classes/pointer.xml"
      "${DOCS}/modules/classes/surface.xml"
      "${INCLUDE_OUTPUT}/modules/display.h"
      "${CMAKE_CURRENT_SOURCE_DIR}/idl.h"
      "${CMAKE_CURRENT_SOURCE_DIR}/module_def.c"
      "${CMAKE_CURRENT_SOURCE_DIR}/prototypes.h")

   list (APPEND COMMAND_LIST COMMAND ${CMAKE_COMMAND} -E echo "[idl_c] ${ORIGO_CMD} ${IDL_C_SCRIPT} --log-warning src=${MOD}.tdl sdk=${PROJECT_SOURCE_DIR} output-proto=prototypes.h output-defs=module_def.c")
   list (APPEND COMMAND_LIST COMMAND ${CMAKE_COMMAND} -E echo "[idl_comp] ${ORIGO_CMD} ${IDL_COMPILE_SCRIPT} --log-warning src=${MOD}.tdl output=${CMAKE_CURRENT_SOURCE_DIR}/idl.h sdk=${PROJECT_SOURCE_DIR} format=c")

   definition_byproducts (OUTPUTS ${DISPLAY_OUTPUTS})
   add_custom_command (OUTPUT "${DISPLAY_STAMP}"
      ${OUTPUTS}
      ${COMMAND_LIST}
      COMMAND ${ORIGO_CMD} ${IDL_C_SCRIPT} "--log-warning" "src=${MOD}.tdl" "sdk=${PROJECT_SOURCE_DIR}"
              "output-proto=prototypes.h" "output-defs=module_def.c"
      COMMAND ${ORIGO_CMD} ${IDL_COMPILE_SCRIPT} "--log-warning" "src=${MOD}.tdl" "output=${CMAKE_CURRENT_SOURCE_DIR}/idl.h"
              "sdk=${PROJECT_SOURCE_DIR}" "format=c"
      COMMAND ${CMAKE_COMMAND} -E touch "${DISPLAY_STAMP}"
      DEPENDS
         "${MOD}.tdl"
         ${FUNCTIONS}
         "lib_surfaces.cpp"
      WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
      COMMENT "Producing C definition files for the ${MOD} module"
      VERBATIM)

   add_custom_target (display_defs DEPENDS "${DISPLAY_STAMP}")

   register_generated_header_target (display_defs)
endif ()

add_library (${MOD})

set_module_defaults (${MOD} "Gfx")

target_include_directories (${MOD} PRIVATE
   "${CMAKE_CURRENT_SOURCE_DIR}/lib")

target_link_libraries (${MOD} PUBLIC unicode)
target_link_libraries (${MOD} PUBLIC linear_rgb)
target_link_libraries (${MOD} PRIVATE ${MATH_LINK})

if (UNIT_TESTS)
   target_compile_definitions (${MOD} PRIVATE UNIT_TESTS)
   add_executable (test_display_headless "tests/test_headless_driver.cpp" ${DISPLAY_DRIVERS})
   set_target_properties (test_display_headless PROPERTIES CXX_STANDARD 20)
   add_test (NAME display_headless_driver COMMAND test_display_headless)
   set_tests_properties (display_headless_driver PROPERTIES LABELS "display;suite_graphics")
endif ()

# Usage counters for the software blitting paths, printed to stderr when the module is expunged.  Diagnostic only;
# the counters add atomic increments to the blitting loops.

option (DISPLAY_BLIT_STATS "Count the software blitting paths used by the Display module" OFF)
if (DISPLAY_BLIT_STATS)
   target_compile_definitions (${MOD} PRIVATE DISPLAY_BLIT_STATS)
endif ()

flute_test (display_keyboard_routing "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_keyboard_routing.tiri" LABELS suite_graphics)
flute_test (display_surface_focus "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_surface_focus.tiri" LABELS suite_graphics)
flute_test (display_capture "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_capture_display.tiri" LABELS suite_graphics)

# Manual tests for changes to the Bitmap object
# flute_test (display_bitmap_blend "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_bitmap_blend.tiri" LABELS suite_graphics)
# flute_test (display_bitmap_premultiply "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_bitmap_premultiply.tiri"
#    LABELS suite_graphics)
# flute_test (display_bitmap_opacity "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_bitmap_opacity.tiri" LABELS suite_graphics)
# flute_test (display_bitmap_greyscale "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_bitmap_greyscale.tiri"
#    LABELS suite_graphics)

if (UNIT_TESTS AND (CMAKE_SYSTEM_NAME STREQUAL "Linux" OR WIN32))
   flute_test (display_native_drop "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_native_drop.tiri" LABELS suite_graphics)
endif ()

if (WIN32)
   target_compile_definitions (${MOD} PRIVATE DISPLAY_WINDOWS_DRIVER WIN_DRAGDROP)
   target_link_libraries (${MOD} PRIVATE ole32 oleaut32 uuid)
   target_sources (${MOD} PRIVATE ${FUNCTIONS} ${DISPLAY_DRIVERS} "win32/clipboard.c" "win32/drag_source.c" ${CLASSES})

   add_library (display-windows)
   target_include_directories (display-windows PRIVATE "${PROJECT_SOURCE_DIR}/include")
   set_target_properties (display-windows PROPERTIES CXX_STANDARD 20)
   target_sources (display-windows PRIVATE
      "drivers/win32/module.cpp"
      "drivers/win32/win32_driver.cpp"
      "drivers/win32/windows.cpp"
      "drivers/win32/handlers.cpp"
      "drivers/win32/controller.cpp"
      "drivers/win32/controller_mapping.cpp")
   target_link_libraries (display-windows PRIVATE unicode gdi32 setupapi uuid xinput dinput8 dxguid wbemuuid ole32
      oleaut32 ${MATH_LINK})

   if (KOTUKU_STATIC)
      target_link_libraries (${MOD} PRIVATE display-windows)
   else ()
      target_sources (display-windows PRIVATE "drivers/win32/exports.def")
      set_target_properties (display-windows PROPERTIES
         PREFIX ""
         POSITION_INDEPENDENT_CODE ON
         ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/release/lib"
         LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/release/lib"
         RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/release/lib")
      if (KOTUKU_INSTALL)
         install (TARGETS display-windows RUNTIME DESTINATION "${LIB_TARGET}")
      endif ()
   endif ()

   if (UNIT_TESTS)
      target_compile_definitions (display-windows PRIVATE WIN32_DRIVER_TESTS)
      add_executable (test_display_windows_controller "tests/test_windows_controller.cpp"
         "drivers/win32/controller_mapping.cpp")
      set_target_properties (test_display_windows_controller PROPERTIES CXX_STANDARD 20)
      add_test (NAME display_windows_controller COMMAND test_display_windows_controller)
      set_tests_properties (display_windows_controller PROPERTIES LABELS "display;suite_graphics")

      add_executable (test_display_windows_driver "tests/test_windows_driver.cpp")
      target_link_libraries (test_display_windows_driver PRIVATE display-windows gdi32 user32 dwmapi)
      if (KOTUKU_STATIC)
         target_link_libraries (test_display_windows_driver PRIVATE kotuku_static)
      endif ()
      set_target_properties (test_display_windows_driver PROPERTIES CXX_STANDARD 20)
      if (NOT KOTUKU_STATIC)
         add_custom_command (TARGET test_display_windows_driver POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:display-windows>"
               "$<TARGET_FILE_DIR:test_display_windows_driver>")
      endif ()
      add_test (NAME display_windows_driver COMMAND test_display_windows_driver)
      set_tests_properties (display_windows_driver PROPERTIES LABELS "display;desktop;suite_graphics" RUN_SERIAL TRUE)

      # The OLE adapter test calls the drop target directly.  It needs a window station for its small non-activating
      # window, but never moves the cursor or changes the clipboard, so it runs with the standard presets.

      add_executable (test_display_windows_drop "tests/test_windows_drop.c")
      target_include_directories (test_display_windows_drop PRIVATE "${PROJECT_SOURCE_DIR}/include")
      target_link_libraries (test_display_windows_drop PRIVATE ole32 shell32 user32 uuid)
      add_test (NAME display_windows_drop COMMAND test_display_windows_drop)
      set_tests_properties (display_windows_drop PROPERTIES LABELS "display;suite_graphics" RUN_SERIAL TRUE TIMEOUT 30)

      # The import test runs DoDragDrop() from a separate process and drives the real cursor with SendInput(), so it
      # requires an unlocked desktop that is not in use.  The 'desktop' label is excluded from the standard presets;
      # run it with: ctest --preset agents-platform-desktop

      if (BUILD_TESTS)
         if (RUN_ANYWHERE)
            set (WINDOWS_DROP_ORIGO "${CMAKE_INSTALL_PREFIX}/origo")
         else ()
            set (WINDOWS_DROP_ORIGO "${CMAKE_INSTALL_PREFIX}/bin/origo")
         endif ()

         add_test (NAME display_windows_drop_import
            COMMAND "${WINDOWS_DROP_ORIGO}" --no-crash-handler --log-warning --gfx-driver=windows
               "${FLUTE_SCRIPT}" "file=${CMAKE_CURRENT_SOURCE_DIR}/tests/test_windows_drop.tiri"
               "source=$<TARGET_FILE:test_display_windows_drop>"
            WORKING_DIRECTORY "${CMAKE_INSTALL_PREFIX}")

         set_tests_properties (display_windows_drop_import PROPERTIES
            LABELS "display;desktop;suite_graphics" RUN_SERIAL TRUE
            TIMEOUT 60)

         # The export test starts internal drags that leave the Kotuku window, with the same executable acting as the
         # native OLE recipient and driving the cursor.  It shares the import test's desktop requirements.

         add_test (NAME display_windows_drag_export
            COMMAND "${WINDOWS_DROP_ORIGO}" --no-crash-handler --log-warning --gfx-driver=windows
               "${FLUTE_SCRIPT}" "file=${CMAKE_CURRENT_SOURCE_DIR}/tests/test_windows_drag_export.tiri"
               "target=$<TARGET_FILE:test_display_windows_drop>"
            WORKING_DIRECTORY "${CMAKE_INSTALL_PREFIX}")

         set_tests_properties (display_windows_drag_export PROPERTIES
            LABELS "display;desktop;suite_graphics" RUN_SERIAL TRUE
            TIMEOUT 120)
      endif ()
   endif ()
elseif (ANDROID)
   target_compile_definitions (${MOD} PRIVATE DISPLAY_ANDROID_DRIVER)
   target_sources (${MOD} PRIVATE ${FUNCTIONS} ${DISPLAY_DRIVERS} ${CLASSES})

   add_library (display-android)
   target_include_directories (display-android PRIVATE "${PROJECT_SOURCE_DIR}/include")
   set_target_properties (display-android PROPERTIES CXX_STANDARD 20)
   set_target_properties (display-android PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
   target_sources (display-android PRIVATE
      "drivers/android/module.cpp"
      "drivers/android/android_driver.cpp"
      "drivers/android/lib_pixels.cpp")
   target_link_libraries (display-android PRIVATE unicode android EGL GLESv1_CM ${MATH_LINK})

   if (KOTUKU_STATIC)
      target_link_libraries (${MOD} PRIVATE display-android)
   else ()
      set_target_properties (display-android PROPERTIES
         PREFIX ""
         POSITION_INDEPENDENT_CODE ON
         LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/release/lib"
         RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/release/lib")
      if (KOTUKU_INSTALL)
         install (TARGETS display-android
            RUNTIME DESTINATION "${LIB_TARGET}"
            ARCHIVE DESTINATION "${LIB_TARGET}"
            LIBRARY DESTINATION "${LIB_TARGET}")
      endif ()
   endif ()
   # GL2 Link: -ljnigraphics -lEGL -lGLESv2 -DGLES2
   # GL3 Link: -ljnigraphics -lEGL -lGLESv3 -DGLES3
else ()
   add_compile_options (-Wno-strict-overflow)

   target_sources (${MOD} PRIVATE ${FUNCTIONS} ${DISPLAY_DRIVERS} ${CLASSES} "linux/controller.cpp")
   if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
      target_sources (${MOD} PRIVATE "linux/controller_mapping.cpp" "linux/desktop_entry.cpp"
         "linux/graphics_hardware.cpp")
   endif ()

   # lld requires every named export to be defined.  Only unit test builds compile the driver test hooks.
   function (set_display_driver_exports Driver)
      if (UNIT_TESTS)
         set (EXPORT_MAP "${CMAKE_CURRENT_SOURCE_DIR}/drivers/${Driver}/exports.map")
      else ()
         set (EXPORT_MAP "${CMAKE_CURRENT_SOURCE_DIR}/drivers/exports.map")
      endif ()
      target_link_options (display-${Driver} PRIVATE "LINKER:--version-script=${EXPORT_MAP}")
      set_property (TARGET display-${Driver} APPEND PROPERTY LINK_DEPENDS "${EXPORT_MAP}")
   endfunction ()

   # Wayland support

   find_package (PkgConfig QUIET)

   if (PkgConfig_FOUND)
      pkg_check_modules (WAYLAND_CLIENT QUIET IMPORTED_TARGET wayland-client)
      pkg_check_modules (WAYLAND_CURSOR QUIET IMPORTED_TARGET wayland-cursor)
      pkg_check_modules (XKBCOMMON QUIET IMPORTED_TARGET xkbcommon)
      pkg_check_modules (WAYLAND_PROTOCOLS QUIET wayland-protocols)
   endif ()

   find_program (WAYLAND_SCANNER wayland-scanner)

   if (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND WAYLAND_CLIENT_FOUND AND WAYLAND_CURSOR_FOUND
         AND XKBCOMMON_FOUND AND WAYLAND_PROTOCOLS_FOUND
         AND WAYLAND_SCANNER)

      set (XDG_SHELL_XML "${WAYLAND_PROTOCOLS_PREFIX}/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml")

      if (EXISTS "${XDG_SHELL_XML}")
         set (XDG_SHELL_HEADER "${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-client-protocol.h")
         set (XDG_SHELL_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-protocol.c")
         set (XDG_DECORATION_XML
            "${WAYLAND_PROTOCOLS_PREFIX}/share/wayland-protocols/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml")
         set (WAYLAND_EXTRA_SOURCES)

         foreach (PROTOCOL pointer-constraints relative-pointer)
            set (PROTOCOL_XML "${WAYLAND_PROTOCOLS_PREFIX}/share/wayland-protocols/unstable/${PROTOCOL}/${PROTOCOL}-unstable-v1.xml")
            if (EXISTS "${PROTOCOL_XML}")
               set (PROTOCOL_HEADER "${CMAKE_CURRENT_BINARY_DIR}/${PROTOCOL}-client-protocol.h")
               set (PROTOCOL_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/${PROTOCOL}-protocol.c")
               add_custom_command (OUTPUT "${PROTOCOL_HEADER}" "${PROTOCOL_SOURCE}"
                  COMMAND ${WAYLAND_SCANNER} client-header "${PROTOCOL_XML}" "${PROTOCOL_HEADER}"
                  COMMAND ${WAYLAND_SCANNER} private-code "${PROTOCOL_XML}" "${PROTOCOL_SOURCE}"
                  DEPENDS "${PROTOCOL_XML}" VERBATIM)
               list (APPEND WAYLAND_EXTRA_SOURCES "${PROTOCOL_HEADER}" "${PROTOCOL_SOURCE}")
               if (PROTOCOL STREQUAL "pointer-constraints")
                  set (WAYLAND_POINTER_CONSTRAINTS_AVAILABLE TRUE)
               else ()
                  set (WAYLAND_RELATIVE_POINTER_AVAILABLE TRUE)
               endif ()
            endif ()
         endforeach ()

         set (CURSOR_SHAPE_XML
            "${WAYLAND_PROTOCOLS_PREFIX}/share/wayland-protocols/staging/cursor-shape/cursor-shape-v1.xml")
         set (TABLET_XML "${WAYLAND_PROTOCOLS_PREFIX}/share/wayland-protocols/unstable/tablet/tablet-unstable-v2.xml")
         if (EXISTS "${CURSOR_SHAPE_XML}" AND EXISTS "${TABLET_XML}")
            set (CURSOR_SHAPE_HEADER "${CMAKE_CURRENT_BINARY_DIR}/cursor-shape-client-protocol.h")
            set (CURSOR_SHAPE_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/cursor-shape-protocol.c")
            add_custom_command (OUTPUT "${CURSOR_SHAPE_HEADER}" "${CURSOR_SHAPE_SOURCE}"
               COMMAND ${WAYLAND_SCANNER} client-header "${CURSOR_SHAPE_XML}" "${CURSOR_SHAPE_HEADER}"
               COMMAND ${WAYLAND_SCANNER} private-code "${CURSOR_SHAPE_XML}" "${CURSOR_SHAPE_SOURCE}"
               DEPENDS "${CURSOR_SHAPE_XML}" VERBATIM)
            list (APPEND WAYLAND_EXTRA_SOURCES "${CURSOR_SHAPE_HEADER}" "${CURSOR_SHAPE_SOURCE}")
            set (TABLET_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/tablet-v2-protocol.c")
            add_custom_command (OUTPUT "${TABLET_SOURCE}"
               COMMAND ${WAYLAND_SCANNER} private-code "${TABLET_XML}" "${TABLET_SOURCE}"
               DEPENDS "${TABLET_XML}" VERBATIM)
            list (APPEND WAYLAND_EXTRA_SOURCES "${TABLET_SOURCE}")
            set (WAYLAND_CURSOR_SHAPE_AVAILABLE TRUE)
         endif ()

         if (EXISTS "${XDG_DECORATION_XML}")
            set (XDG_DECORATION_HEADER "${CMAKE_CURRENT_BINARY_DIR}/xdg-decoration-client-protocol.h")
            set (XDG_DECORATION_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/xdg-decoration-protocol.c")
            add_custom_command (OUTPUT "${XDG_DECORATION_HEADER}" "${XDG_DECORATION_SOURCE}"
               COMMAND ${WAYLAND_SCANNER} client-header "${XDG_DECORATION_XML}" "${XDG_DECORATION_HEADER}"
               COMMAND ${WAYLAND_SCANNER} private-code "${XDG_DECORATION_XML}" "${XDG_DECORATION_SOURCE}"
               DEPENDS "${XDG_DECORATION_XML}" VERBATIM)
            list (APPEND WAYLAND_EXTRA_SOURCES "${XDG_DECORATION_HEADER}" "${XDG_DECORATION_SOURCE}")
            set (WAYLAND_XDG_DECORATION_AVAILABLE TRUE)
         endif ()

         set (FRACTIONAL_SCALE_XML
            "${WAYLAND_PROTOCOLS_PREFIX}/share/wayland-protocols/staging/fractional-scale/fractional-scale-v1.xml")
         set (VIEWPORTER_XML
            "${WAYLAND_PROTOCOLS_PREFIX}/share/wayland-protocols/stable/viewporter/viewporter.xml")
         if (EXISTS "${FRACTIONAL_SCALE_XML}" AND EXISTS "${VIEWPORTER_XML}")
            foreach (PROTOCOL fractional-scale viewporter)
               if (PROTOCOL STREQUAL "fractional-scale")
                  set (PROTOCOL_XML "${FRACTIONAL_SCALE_XML}")
               else ()
                  set (PROTOCOL_XML "${VIEWPORTER_XML}")
               endif ()
               set (PROTOCOL_HEADER "${CMAKE_CURRENT_BINARY_DIR}/${PROTOCOL}-client-protocol.h")
               set (PROTOCOL_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/${PROTOCOL}-protocol.c")
               add_custom_command (OUTPUT "${PROTOCOL_HEADER}" "${PROTOCOL_SOURCE}"
                  COMMAND ${WAYLAND_SCANNER} client-header "${PROTOCOL_XML}" "${PROTOCOL_HEADER}"
                  COMMAND ${WAYLAND_SCANNER} private-code "${PROTOCOL_XML}" "${PROTOCOL_SOURCE}"
                  DEPENDS "${PROTOCOL_XML}" VERBATIM)
               list (APPEND WAYLAND_EXTRA_SOURCES "${PROTOCOL_HEADER}" "${PROTOCOL_SOURCE}")
            endforeach ()
            set (WAYLAND_FRACTIONAL_SCALE_AVAILABLE TRUE)
         endif ()

         add_custom_command (OUTPUT "${XDG_SHELL_HEADER}" "${XDG_SHELL_SOURCE}"
            COMMAND ${WAYLAND_SCANNER} client-header "${XDG_SHELL_XML}" "${XDG_SHELL_HEADER}"
            COMMAND ${WAYLAND_SCANNER} private-code "${XDG_SHELL_XML}" "${XDG_SHELL_SOURCE}"
            DEPENDS "${XDG_SHELL_XML}" VERBATIM)

         target_compile_definitions (${MOD} PRIVATE DISPLAY_WAYLAND_DRIVER)
         add_library (display-wayland)
         if (WAYLAND_POINTER_CONSTRAINTS_AVAILABLE)
            target_compile_definitions (display-wayland PRIVATE WAYLAND_POINTER_CONSTRAINTS)
         endif ()
         if (WAYLAND_RELATIVE_POINTER_AVAILABLE)
            target_compile_definitions (display-wayland PRIVATE WAYLAND_RELATIVE_POINTER)
         endif ()
         if (WAYLAND_CURSOR_SHAPE_AVAILABLE)
            target_compile_definitions (display-wayland PRIVATE WAYLAND_CURSOR_SHAPE)
         endif ()
         if (WAYLAND_FRACTIONAL_SCALE_AVAILABLE)
            target_compile_definitions (display-wayland PRIVATE WAYLAND_FRACTIONAL_SCALE)
         endif ()

         target_include_directories (display-wayland PRIVATE "${PROJECT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_BINARY_DIR}")

         set_target_properties (display-wayland PROPERTIES CXX_STANDARD 20
            CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)

         target_sources (display-wayland PRIVATE "drivers/wayland/module.cpp"
            "drivers/wayland/wayland_driver.cpp"
            "${XDG_SHELL_SOURCE}" "${XDG_SHELL_HEADER}"
            ${WAYLAND_EXTRA_SOURCES})

         if (NOT KOTUKU_STATIC)
            target_sources (display-wayland PRIVATE "driver/headless.cpp")
         endif ()

         if (WAYLAND_XDG_DECORATION_AVAILABLE)
            target_compile_definitions (display-wayland PRIVATE WAYLAND_XDG_DECORATION)
         endif ()

         target_link_libraries (display-wayland PRIVATE PkgConfig::WAYLAND_CLIENT
            PkgConfig::WAYLAND_CURSOR PkgConfig::XKBCOMMON)

         if (UNIT_TESTS)
            if (NOT KOTUKU_STATIC)
               target_compile_definitions (display-wayland PRIVATE WAYLAND_DRIVER_TESTS)
               add_executable (test_display_wayland_drop "tests/test_wayland_drop.cpp")
               target_link_libraries (test_display_wayland_drop PRIVATE display-wayland PkgConfig::WAYLAND_CLIENT)
               set_target_properties (test_display_wayland_drop PROPERTIES CXX_STANDARD 20)
               add_test (NAME display_wayland_drop COMMAND test_display_wayland_drop)
               set_tests_properties (display_wayland_drop PROPERTIES LABELS "display;suite_graphics")
            endif ()
            add_executable (test_display_wayland_decorations "tests/test_wayland_decorations.cpp")
            add_dependencies (test_display_wayland_decorations display-wayland)
            target_include_directories (test_display_wayland_decorations PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
            target_link_libraries (test_display_wayland_decorations PRIVATE PkgConfig::WAYLAND_CLIENT)
            set_target_properties (test_display_wayland_decorations PROPERTIES CXX_STANDARD 20)
            add_test (NAME display_wayland_decorations COMMAND test_display_wayland_decorations)
            set_tests_properties (display_wayland_decorations PROPERTIES LABELS "display;suite_graphics")
         endif ()

         if (KOTUKU_STATIC)
            target_link_libraries (${MOD} PRIVATE display-wayland)
         else ()
            set_display_driver_exports (wayland)
            set_target_properties (display-wayland PROPERTIES PREFIX "" POSITION_INDEPENDENT_CODE ON
               LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/release/lib"
               RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/release/lib")
            if (KOTUKU_INSTALL)
               install (TARGETS display-wayland RUNTIME DESTINATION "${LIB_TARGET}"
                  ARCHIVE DESTINATION "${LIB_TARGET}" LIBRARY DESTINATION "${LIB_TARGET}")
            endif ()
         endif ()
      endif ()
   endif ()

   if (X11_FOUND)
      # Apt package requirements: libxfixes-dev libxrandr-dev libxxf86vm-dev

      target_compile_definitions (${MOD} PRIVATE DISPLAY_X11_DRIVER)
      add_library (display-x11)
      target_include_directories (display-x11 PRIVATE "${PROJECT_SOURCE_DIR}/include")
      set_target_properties (display-x11 PROPERTIES CXX_STANDARD 20)
      set_target_properties (display-x11 PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
      if (NOT KOTUKU_STATIC)
         set_display_driver_exports (x11)
         set_target_properties (display-x11 PROPERTIES
            PREFIX ""
            POSITION_INDEPENDENT_CODE ON
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/release/lib"
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/release/lib")
         if (KOTUKU_INSTALL)
            install (TARGETS display-x11
               RUNTIME DESTINATION "${LIB_TARGET}"
               ARCHIVE DESTINATION "${LIB_TARGET}"
               LIBRARY DESTINATION "${LIB_TARGET}")
         endif ()
      endif ()

      target_sources (display-x11 PRIVATE
         "drivers/x11/module.cpp"
         "drivers/x11/x11_driver.cpp"
         "drivers/x11/handlers.cpp"
         "drivers/x11/lib_pixels.cpp"
         "drivers/x11/xdnd.cpp")
      target_link_libraries (display-x11 PRIVATE unicode Xrender Xext X11)
      set (X11_DRIVER_DEFINITIONS)

      if (X11_Xrandr_FOUND)
         target_link_libraries (display-x11 PRIVATE Xrandr)
         list (APPEND X11_DRIVER_DEFINITIONS XRANDR_ENABLED)
      endif ()

      if (X11_Xfixes_FOUND)
         target_include_directories (display-x11 PRIVATE "${X11_Xfixes_INCLUDE_PATH}")
         target_link_libraries (display-x11 PRIVATE "${X11_Xfixes_LIB}")
         list (APPEND X11_DRIVER_DEFINITIONS XFIXES_ENABLED)
         message (STATUS "XFixes found - X11 clipboard receive support enabled")
      else ()
         message (STATUS "XFixes not found - X11 clipboard receive support disabled")
      endif ()

      # Applied at target level because x11_native.h guards its extension headers on these definitions, and every
      # file that includes it must agree on the layout of the structures that the header declares.

      if (X11_DRIVER_DEFINITIONS)
         target_compile_definitions (display-x11 PRIVATE ${X11_DRIVER_DEFINITIONS})
      endif ()

      if (KOTUKU_STATIC)
         target_link_libraries (${MOD} PRIVATE display-x11)
      endif ()

      if (UNIT_TESTS AND NOT KOTUKU_STATIC)
         target_compile_definitions (display-x11 PRIVATE X11_DRIVER_TESTS)
         add_executable (test_display_x11_driver "tests/test_x11_driver.cpp")
         target_compile_definitions (test_display_x11_driver PRIVATE X11_DRIVER_TESTS)
         target_link_libraries (test_display_x11_driver PRIVATE display-x11 X11 Xext)
         set_target_properties (test_display_x11_driver PROPERTIES CXX_STANDARD 20)
         # Clipboard ownership and synthetic pointer input require a private X server for the standard test suite.
         # Without one, these tests use the desktop preset, which requires the user's consent.
         find_program (XVFB_RUN_PROGRAM xvfb-run)
         if (XVFB_RUN_PROGRAM)
            add_test (NAME display_x11_driver
               COMMAND "${XVFB_RUN_PROGRAM}" -a -s "-screen 0 1024x768x24 -nolisten tcp"
                  $<TARGET_FILE:test_display_x11_driver>)
            set_tests_properties (display_x11_driver PROPERTIES
               LABELS "display;suite_graphics"
               ENVIRONMENT_MODIFICATION "KOTUKU_XDISPLAY=unset:")
         else ()
            add_test (NAME display_x11_driver COMMAND test_display_x11_driver)
            set_tests_properties (display_x11_driver PROPERTIES LABELS "display;desktop;suite_graphics")
         endif ()
      endif ()
   endif ()
endif ()

# Flute normally runs under headless mode.  Run these tests manually against their native display driver, for example:
# origo tools/flute.tiri file=src/display/tests/test_x11_clipboard.tiri --gfx-driver=x11 --log-warning
# "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_wayland_window_state.tiri")
# "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_wayland_clipboard.tiri")
# "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_x11_clipboard.tiri")
