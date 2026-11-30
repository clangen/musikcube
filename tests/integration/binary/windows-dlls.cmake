# verify the exported core ABI and the imports of both frontends.
add_test(NAME musikcube.integration.windows_core_dll COMMAND "${CMAKE_COMMAND}"
  "-DLINKER=${CMAKE_LINKER}" "-DLIBRARY=$<TARGET_FILE:musikcore>"
  "-DGUI=$<TARGET_FILE:musikcube>" "-DCONSOLE=$<TARGET_FILE:musikcube-cmd>"
  "-DEXPECT_SYSTEM_TLS=${MUSIKCORE_USE_ASIO_WINTLS}"
  "-DEXPECT_SYSTEM_HTTP=${MUSIKCORE_USE_WINDOWS_HTTP_CLIENT}"
  "-DALLOWLIST=${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/exports.txt"
  -P "${PROJECT_SOURCE_DIR}/tests/scripts/check-windows-core-dll.cmake")
set_tests_properties(musikcube.integration.windows_core_dll PROPERTIES
  LABELS "integration;musikcube;abi;contract")
add_dependencies(musikcube_integration_tests musikcube musikcube-cmd)

# run the same x64 and static CRT check used for the packaged vendor binaries.
add_test(NAME musikcube.integration.windows_static_runtime COMMAND "${MUSIKCORE_TEST_NODE}"
  "${PROJECT_SOURCE_DIR}/script/build-vendor-libraries-windows.js"
  --audit-directory "$<TARGET_FILE_DIR:musikcube>")
set_tests_properties(musikcube.integration.windows_static_runtime PROPERTIES
  LABELS "integration;musikcube;packaging;contract")
