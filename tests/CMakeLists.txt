find_program(MUSIKCORE_TEST_NODE NAMES node)
if(NOT MUSIKCORE_TEST_NODE)
  message(FATAL_ERROR "Node.js is required for isolated ABI test fixtures")
endif()

set(isolated_test "${PROJECT_SOURCE_DIR}/tests/scripts/run-isolated-test.js")
set(isolated_root "${CMAKE_CURRENT_BINARY_DIR}/bin/isolated")

add_custom_target(musikcube_unit_tests)
add_custom_target(musikcube_integration_tests)
add_custom_target(musikcube_ui_tests)
add_custom_target(musikcube_tests)
add_dependencies(musikcube_tests musikcube_unit_tests musikcube_integration_tests musikcube_ui_tests)

include(unit/core.cmake)
include(unit/public-api.cmake)
include(unit/musikcore/audio.cmake)
include(unit/musikcore/plugins.cmake)
include(unit/musikcube/app.cmake)

include(integration/api/abi.cmake)
include(integration/app/library-switch.cmake)
include(integration/binary/contracts.cmake)
include(integration/library/typed-queries.cmake)
include(integration/performance/core-api.cmake)
include(integration/plugins/contracts.cmake)

include(ui/driver/tests.cmake)

if(WIN32)
  get_property(test_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
  set_target_properties(${test_targets} PROPERTIES
    EXCLUDE_FROM_ALL TRUE
    EXCLUDE_FROM_DEFAULT_BUILD TRUE)
endif()
