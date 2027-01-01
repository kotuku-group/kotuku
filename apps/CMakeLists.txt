# Application script tests.

flute_test (apps_find "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_find.tiri")
flute_test (apps_vuepoint_tiles "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_vuepoint_tiles.tiri")

if (NOT DISABLE_HTTP AND NOT DISABLE_NETWORK)
   flute_test (apps_proximity "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_proximity.tiri" LABELS suite_network)
   flute_test (apps_tuku "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_tuku.tiri" LABELS suite_network)
   flute_test (apps_tuku_server "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_tuku_server.tiri" LABELS suite_network)
endif ()
