# This application helper is header-only and needs no running core context.
add_executable(musikcube_async_callback_scope_test unit/musikcube/async-callback-scope.cpp)
target_include_directories(musikcube_async_callback_scope_test PRIVATE
  "${PROJECT_SOURCE_DIR}/src/musikcube/tui" "${PROJECT_SOURCE_DIR}/include")
set_target_properties(musikcube_async_callback_scope_test PROPERTIES
  CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_dependencies(musikcube_unit_tests musikcube_async_callback_scope_test)
add_test(NAME musikcube.unit.async_callback_scope COMMAND musikcube_async_callback_scope_test)
set_tests_properties(musikcube.unit.async_callback_scope PROPERTIES LABELS "unit;musikcube;app" TIMEOUT 10)

add_executable(musikcube_transport_format_test unit/musikcube/transport-format.cpp)
target_include_directories(musikcube_transport_format_test PRIVATE
  "${PROJECT_SOURCE_DIR}/src/musikcube/tui" "${PROJECT_SOURCE_DIR}/include")
set_target_properties(musikcube_transport_format_test PROPERTIES
  CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_dependencies(musikcube_unit_tests musikcube_transport_format_test)
add_test(NAME musikcube.unit.transport_format COMMAND musikcube_transport_format_test)
set_tests_properties(musikcube.unit.transport_format PROPERTIES LABELS "unit;musikcube;transport" TIMEOUT 10)

add_executable(musikcube_album_headers_test unit/musikcube/album-headers.cpp)
target_include_directories(musikcube_album_headers_test PRIVATE "${PROJECT_SOURCE_DIR}/src/musikcube/tui")
set_target_properties(musikcube_album_headers_test PROPERTIES
  CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_dependencies(musikcube_unit_tests musikcube_album_headers_test)
add_test(NAME musikcube.unit.album_headers COMMAND musikcube_album_headers_test)
set_tests_properties(musikcube.unit.album_headers PROPERTIES LABELS "unit;musikcube;browse" TIMEOUT 10)

set(smart_rules_dir "${PROJECT_SOURCE_DIR}/src/musikcube/tui/app/model")
add_executable(musikcube_smart_rules_test
  unit/musikcube/smart-playlists/rules.cpp "${smart_rules_dir}/SmartPlaylistRules.cpp")
target_include_directories(musikcube_smart_rules_test PRIVATE "${smart_rules_dir}" "${PROJECT_SOURCE_DIR}/include")
set_target_properties(musikcube_smart_rules_test PROPERTIES
  CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_dependencies(musikcube_unit_tests musikcube_smart_rules_test)
add_test(NAME musikcube.unit.smart_rules COMMAND musikcube_smart_rules_test)
set_tests_properties(musikcube.unit.smart_rules PROPERTIES LABELS "unit;musikcube;playlists" TIMEOUT 10)

add_executable(musikcube_smart_date_test unit/musikcube/smart-date.cpp)
target_include_directories(musikcube_smart_date_test PRIVATE "${PROJECT_SOURCE_DIR}/src/musikcube/tui")
set_target_properties(musikcube_smart_date_test PROPERTIES
  CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_dependencies(musikcube_unit_tests musikcube_smart_date_test)
add_test(NAME musikcube.unit.smart_date COMMAND musikcube_smart_date_test)
set_tests_properties(musikcube.unit.smart_date PROPERTIES LABELS "unit;musikcube;playlists" TIMEOUT 10)
if(UNIX)
  set_tests_properties(musikcube.unit.smart_date PROPERTIES ENVIRONMENT "TZ=PST8PDT,M3.2.0,M11.1.0")
endif()

set(visualizer_dir "${PROJECT_SOURCE_DIR}/src/musikcube/tui/app/visualizer")
add_executable(musikcube_visualizer_test unit/musikcube/visualizer.cpp
  "${visualizer_dir}/Renderer.cpp" "${visualizer_dir}/Nightfall.cpp" "${visualizer_dir}/Galleria.cpp")
target_include_directories(musikcube_visualizer_test PRIVATE
  "${PROJECT_SOURCE_DIR}/src/musikcube/tui" "${PROJECT_SOURCE_DIR}/src/musikcube/tui/cursespp"
  "${PROJECT_SOURCE_DIR}/include")
set_target_properties(musikcube_visualizer_test PROPERTIES
  CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_dependencies(musikcube_unit_tests musikcube_visualizer_test)
add_test(NAME musikcube.unit.visualizer COMMAND musikcube_visualizer_test)
set_tests_properties(musikcube.unit.visualizer PROPERTIES LABELS "unit;musikcube;visualizer" TIMEOUT 10)
