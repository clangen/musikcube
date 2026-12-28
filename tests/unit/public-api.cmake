add_executable(musikcore_abi_header_test
  unit/musikcore/api-impl/sdk/header.c
  unit/musikcore/api-impl/sdk/header.cpp
  unit/musikcore/api-impl/sdk/error.cpp
  "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/common/error.cpp"
  "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/common/version.cpp"
  "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/common/string.cpp"
)
target_include_directories(musikcore_abi_header_test PRIVATE
  "${PROJECT_SOURCE_DIR}/include"
  "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/common"
)
if(MSVC)
  # keep allocation fault injection out of the debug iterator proxy created
  # by the noexcept std::string constructor.
  target_compile_definitions(musikcore_abi_header_test PRIVATE _ITERATOR_DEBUG_LEVEL=0)
endif()
set_target_properties(musikcore_abi_header_test PROPERTIES
  C_STANDARD 11
  C_STANDARD_REQUIRED ON
  C_EXTENSIONS OFF
  CXX_STANDARD 11
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin"
)

add_test(NAME musikcore.abi.header COMMAND musikcore_abi_header_test)
set_tests_properties(musikcore.abi.header PROPERTIES LABELS "unit;musikcore;abi;contract")

add_test(NAME musikcore.abi.inventory COMMAND "${MUSIKCORE_TEST_NODE}"
  "${PROJECT_SOURCE_DIR}/tests/scripts/audit-core-api.js" --check)
set_tests_properties(musikcore.abi.inventory PROPERTIES LABELS "unit;musikcore;abi;contract")

# measure both public C interfaces using the target compiler and its actual ABI.
set(abi_include "${PROJECT_SOURCE_DIR}/include/musikcore")
file(GLOB_RECURSE abi_headers CONFIGURE_DEPENDS RELATIVE "${abi_include}" "${abi_include}/*.h")
set(abi_dependencies ${abi_headers})
list(TRANSFORM abi_dependencies PREPEND "${abi_include}/")
set(abi_generator "${PROJECT_SOURCE_DIR}/tests/scripts/generate-abi-layout.js")
set(abi_probe "${CMAKE_CURRENT_BINARY_DIR}/bin/abi-layout.c")
add_custom_command(OUTPUT "${abi_probe}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/bin"
  COMMAND "${MUSIKCORE_TEST_NODE}" "${abi_generator}" "${abi_probe}" ${abi_headers}
  DEPENDS "${abi_generator}" ${abi_dependencies}
  VERBATIM)
add_executable(musikcore_abi_layout "${abi_probe}")
target_include_directories(musikcore_abi_layout PRIVATE "${PROJECT_SOURCE_DIR}/include")
set_target_properties(musikcore_abi_layout PROPERTIES
  C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_dependencies(musikcube_unit_tests musikcore_abi_layout)
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  add_test(NAME musikcore.abi.layout COMMAND "${MUSIKCORE_TEST_NODE}"
    "${PROJECT_SOURCE_DIR}/tests/scripts/check-abi-layout.js" "$<TARGET_FILE:musikcore_abi_layout>"
    "${PROJECT_SOURCE_DIR}/tests/baselines/musikcore-abi-64.json")
  set_tests_properties(musikcore.abi.layout PROPERTIES LABELS "unit;musikcore;abi;contract")
endif()
add_test(NAME musikcore.abi.layout_rules COMMAND "${MUSIKCORE_TEST_NODE}"
  "${PROJECT_SOURCE_DIR}/tests/scripts/check-abi-layout.test.js")
set_tests_properties(musikcore.abi.layout_rules PROPERTIES LABELS "unit;musikcore;abi;contract")

# Compile each public header in its own translation unit using public includes only.
set(public_c_headers plugin/library plugin/playback-remote plugin/indexer plugin/tag plugin/metadata plugin/analyzer plugin/dsp plugin/encoder plugin/settings plugin/audio plugin/services plugin/media plugin/stream plugin/decoder plugin/output abi context subscriptions library playback player media output equalizer indexer visualizer settings plugins plugin paths locale log online musikcore)
set(public_cpp_headers message message-queue plugin/playback-remote plugin/registration plugin/indexer plugin/encoder plugin/dsp plugin/decoder plugin/output plugin/stream plugin/subtrack-source context subscriptions library playback player media output equalizer indexer visualizer settings plugins paths locale log online musikcore track-list-window detail/async detail/string detail/track-page-cache)
set(header_sources)
foreach(header IN LISTS public_c_headers)
  foreach(language IN ITEMS c cpp)
    set(unit "${CMAKE_CURRENT_BINARY_DIR}/bin/headers/${header}.h.${language}")
    file(GENERATE OUTPUT "${unit}" CONTENT "#include <musikcore/${header}.h>\n")
    list(APPEND header_sources "${unit}")
  endforeach()
endforeach()

foreach(header IN LISTS public_cpp_headers)
  set(unit "${CMAKE_CURRENT_BINARY_DIR}/bin/headers/${header}.hpp.cpp")
  file(GENERATE OUTPUT "${unit}" CONTENT "#include <musikcore/${header}.hpp>\n")
  list(APPEND header_sources "${unit}")
endforeach()
add_library(musikcore_public_headers OBJECT ${header_sources} unit/musikcore/api-impl/sdk/windows-min.cpp)
target_include_directories(musikcore_public_headers PRIVATE "${PROJECT_SOURCE_DIR}/include")
set_target_properties(musikcore_public_headers PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON
  C_EXTENSIONS OFF CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
add_dependencies(musikcube_unit_tests musikcore_public_headers)

add_dependencies(musikcube_unit_tests musikcore_abi_header_test)
