if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER MATCHES "zig-[^/]+/bin/c[+][+]$")
  add_test(NAME build.zig.shared_finalizers COMMAND "${MUSIKCORE_TEST_NODE}"
    "${PROJECT_SOURCE_DIR}/tests/scripts/check-zig-shared-finalizers.js"
    "${CMAKE_CXX_COMPILER}" "${CMAKE_C_COMPILER}" "${CMAKE_CURRENT_BINARY_DIR}/bin")
  set_tests_properties(build.zig.shared_finalizers PROPERTIES LABELS "integration;build;contract")
endif()

add_test(NAME build.cxx20_requirements COMMAND "${CMAKE_COMMAND}"
  "-DSOURCE=${PROJECT_SOURCE_DIR}"
  "-DBUILD=${CMAKE_CURRENT_BINARY_DIR}/bin/cxx20-requirements"
  -P "${PROJECT_SOURCE_DIR}/tests/scripts/check-cxx20.cmake")
set_tests_properties(build.cxx20_requirements PROPERTIES LABELS "integration;build;contract" TIMEOUT 60)

add_test(NAME musikcore.abi.link_boundary COMMAND "${CMAKE_COMMAND}"
  "-DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/integration/binary/link-boundary"
  "-DBUILD=${CMAKE_CURRENT_BINARY_DIR}/bin/link-boundary"
  "-DGUARD=${PROJECT_SOURCE_DIR}/.cmake/VerifyCoreBoundary.cmake"
  -P "${PROJECT_SOURCE_DIR}/tests/scripts/check-link-boundary.cmake")
set_tests_properties(musikcore.abi.link_boundary PROPERTIES LABELS "integration;musikcore;abi;contract")
# Configure the real support targets without production/vendor dependencies.
# A tests-disabled build must not require or create the test aggregate targets.
add_test(NAME musikcore.integration.binary.testing_disabled COMMAND "${CMAKE_COMMAND}"
  -S "${CMAKE_CURRENT_SOURCE_DIR}/integration/binary/testing-disabled"
  -B "${CMAKE_CURRENT_BINARY_DIR}/bin/testing-disabled"
  "-DSUPPORT=${PROJECT_SOURCE_DIR}/tests/support")
set_tests_properties(musikcore.integration.binary.testing_disabled PROPERTIES
  LABELS "integration;musikcore;binary;build;contract" TIMEOUT 30)

if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
    AND CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$"
    AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$")
  add_test(NAME musikcube.integration.packaging.standalone_elf
    COMMAND "${MUSIKCORE_TEST_NODE}" "${PROJECT_SOURCE_DIR}/tests/scripts/check-standalone-elf.js"
    "${CMAKE_C_COMPILER}" "${PROJECT_SOURCE_DIR}/script/unix/scan-standalone.js"
    "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures" "${PROJECT_SOURCE_DIR}/script/linux/patch-rpath.sh")
  set_tests_properties(musikcube.integration.packaging.standalone_elf PROPERTIES
    LABELS "integration;musikcube;packaging;contract" TIMEOUT 20)
endif()

# Deliberate faults must fail in both languages; successful probes stay quiet.
if(MUSIKCUBE_SANITIZERS_LIST AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  foreach(language IN ITEMS c cpp)
    add_executable(musikcore_sanitizer_probe_${language} integration/binary/sanitizers/probe.${language})
    set_target_properties(musikcore_sanitizer_probe_${language} PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
    add_dependencies(musikcube_integration_tests musikcore_sanitizer_probe_${language})
    add_test(NAME musikcore.integration.binary.sanitizers.${language}
      COMMAND "${MUSIKCORE_TEST_NODE}" "${PROJECT_SOURCE_DIR}/tests/scripts/check-sanitizers.js"
      "$<TARGET_FILE:musikcore_sanitizer_probe_${language}>" ${MUSIKCUBE_SANITIZERS_LIST})
    set_tests_properties(musikcore.integration.binary.sanitizers.${language} PROPERTIES
      LABELS "integration;musikcore;binary;sanitizer;contract" TIMEOUT 30)
  endforeach()
endif()

# Repeated dlclose must not leave stale global redzones, and an actual overflow
# after reload must still fail. This isolates the AppleClang 21 runtime defect.
if(APPLE AND CMAKE_BUILD_TYPE STREQUAL "Debug" AND "address" IN_LIST MUSIKCUBE_SANITIZERS_LIST)
  foreach(name IN ITEMS short long)
    add_library(musikcore_sanitizer_${name} MODULE integration/binary/sanitizers/module.c)
    set_target_properties(musikcore_sanitizer_${name} PROPERTIES
      LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/sanitizers")
    musikcube_restrict_exports(musikcore_sanitizer_${name} module_name module_byte)
    add_dependencies(musikcube_integration_tests musikcore_sanitizer_${name})
  endforeach()
  target_compile_definitions(musikcore_sanitizer_long PRIVATE
    MODULE_NAME="the considerably longer name of the second instrumented module")
  add_executable(musikcore_sanitizer_reload_test integration/binary/sanitizers/reload.cpp)
  set_target_properties(musikcore_sanitizer_reload_test PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
  add_dependencies(musikcube_integration_tests musikcore_sanitizer_reload_test)
  add_test(NAME musikcore.integration.binary.sanitizer_reload COMMAND "${MUSIKCORE_TEST_NODE}"
    "${PROJECT_SOURCE_DIR}/tests/scripts/check-sanitizer-reload.js"
    "$<TARGET_FILE:musikcore_sanitizer_reload_test>" "$<TARGET_FILE:musikcore_sanitizer_short>"
    "$<TARGET_FILE:musikcore_sanitizer_long>")
  set_tests_properties(musikcore.integration.binary.sanitizer_reload PROPERTIES
    LABELS "integration;musikcore;binary;sanitizer;contract" TIMEOUT 45)
endif()
