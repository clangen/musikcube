if(TARGET musikcube-launcher)
  add_dependencies(musikcube_integration_tests musikcube-launcher musikcube)
  add_test(NAME musikcube.integration.macos_launcher
    COMMAND python3 "${PROJECT_SOURCE_DIR}/tests/scripts/check-macos-launcher.py"
      "${CMAKE_CURRENT_BINARY_DIR}/bin/isolated"
      "$<TARGET_FILE:musikcube-launcher>" "$<TARGET_FILE:musikcube>")
  set_tests_properties(musikcube.integration.macos_launcher PROPERTIES
    LABELS "integration;musikcube;appkit" TIMEOUT 30)
endif()

if(APPLE)
  add_test(NAME musikcore.integration.binary.macos_package COMMAND "${MUSIKCORE_TEST_NODE}"
    "${PROJECT_SOURCE_DIR}/tests/scripts/check-macos-package.js"
    "${CMAKE_CURRENT_BINARY_DIR}/bin/isolated" "${CMAKE_C_COMPILER}" "${CMAKE_COMMAND}")
  set_tests_properties(musikcore.integration.binary.macos_package PROPERTIES
    LABELS "integration;musikcore;packaging;contract" TIMEOUT 60)
endif()

if(UNIX AND CMAKE_NM)
  foreach(host IN ITEMS musikcube musikcubed)
    if(TARGET ${host})
      add_test(NAME ${host}.integration.core_boundary COMMAND "${CMAKE_COMMAND}"
        "-DNM=${CMAKE_NM}" "-DAPPLE=${APPLE}" "-DAPP=$<TARGET_FILE:${host}>"
        "-DSOURCE=${PROJECT_SOURCE_DIR}" "-DHOST=${host}"
        -P "${PROJECT_SOURCE_DIR}/tests/scripts/check-cube-boundary.cmake")
      set_tests_properties(${host}.integration.core_boundary PROPERTIES
        LABELS "integration;${host};abi;contract")
      add_dependencies(musikcube_integration_tests ${host})
    endif()
  endforeach()
endif()

if(UNIX AND CMAKE_NM)
  musikcube_restrict_exports(musikcore_runtime_hardening_test)
  get_property(export_targets GLOBAL PROPERTY MUSIKCUBE_RESTRICTED_TARGETS)
  list(REMOVE_ITEM export_targets musikcore_abi0)
  foreach(target IN LISTS export_targets)
    add_dependencies(musikcube_integration_tests ${target})
    add_test(NAME musikcore.integration.binary.exports.${target} COMMAND "${CMAKE_COMMAND}"
      "-DAPPLE=${APPLE}" "-DNM=${CMAKE_NM}" "-DLIBRARY=$<TARGET_FILE:${target}>"
      "-DALLOWLIST=$<TARGET_PROPERTY:${target},MUSIKCUBE_EXPORT_ALLOWLIST>"
      -P "${PROJECT_SOURCE_DIR}/tests/scripts/check-exports.cmake")
    set_tests_properties(musikcore.integration.binary.exports.${target} PROPERTIES
      LABELS "integration;musikcore;packaging;contract" TIMEOUT 10)
  endforeach()
endif()

add_executable(musikcore_application_media_test "${CMAKE_CURRENT_LIST_DIR}/consumer/media.c"
  "${CMAKE_CURRENT_LIST_DIR}/consumer/media.cpp" media-test.cpp)
target_include_directories(musikcore_application_media_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(musikcore_application_media_test PRIVATE cxx_std_17)
target_link_libraries(musikcore_application_media_test PRIVATE musikcore Threads::Threads ${CMAKE_DL_LIBS})
set_target_properties(musikcore_application_media_test PROPERTIES
  C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
add_dependencies(musikcore_application_media_test musikcore_application_media_fixture musikcore_byte_decoder musikcore_byte_encoder)
set(media_http)
if(TARGET httpdatastream)
  add_dependencies(musikcore_application_media_test httpdatastream)
  set(media_http "$<TARGET_FILE:httpdatastream>")
endif()
add_dependencies(musikcube_integration_tests musikcore_application_media_test)
add_test(NAME musikcore.integration.api.media COMMAND "${MUSIKCORE_TEST_NODE}"
  "${PROJECT_SOURCE_DIR}/tests/scripts/check-application-media.js" "${CMAKE_CURRENT_BINARY_DIR}/bin/isolated"
  "$<TARGET_FILE:musikcore_application_media_test>" "$<TARGET_FILE:musikcore_application_media_fixture>"
  "$<TARGET_FILE:musikcore_byte_decoder>" "$<TARGET_FILE:musikcore_byte_encoder>" ${media_http})
set_tests_properties(musikcore.integration.api.media PROPERTIES
  LABELS "integration;musikcore;media;contract" TIMEOUT 35)
