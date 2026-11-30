add_executable(musikcore_fixed_ring_queue_test unit/common/fixed-ring-queue.cpp)
target_include_directories(musikcore_fixed_ring_queue_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
target_compile_features(musikcore_fixed_ring_queue_test PRIVATE cxx_std_17)
set_target_properties(musikcore_fixed_ring_queue_test PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_test(NAME musikcore.unit.common.fixed_ring_queue COMMAND musikcore_fixed_ring_queue_test)
set_tests_properties(musikcore.unit.common.fixed_ring_queue PROPERTIES LABELS "unit;musikcore;common;contract")

# build both assertion modes even when the enclosing configuration selects one.
# the subprocess driver checks real aborts without terminating the test runner.
foreach(mode IN ITEMS debug ndebug)
  set(target "musikcore_contract_${mode}_test")
  add_executable(${target} unit/common/contract.cpp)
  target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/src")
  target_compile_features(${target} PRIVATE cxx_std_20)
  if(mode STREQUAL "ndebug")
    target_compile_definitions(${target} PRIVATE MUSIKCORE_TEST_NDEBUG=1)
  else()
    target_compile_definitions(${target} PRIVATE MUSIKCORE_TEST_NDEBUG=0)
  endif()
  set_target_properties(${target} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
  add_dependencies(musikcube_unit_tests ${target})
  add_test(NAME musikcore.unit.contract.${mode} COMMAND "${CMAKE_COMMAND}"
    "-DHELPER=$<TARGET_FILE:${target}>" -P "${PROJECT_SOURCE_DIR}/tests/scripts/check-contract.cmake")
  set_tests_properties(musikcore.unit.contract.${mode} PROPERTIES
    LABELS "unit;common;contract" TIMEOUT 20)
endforeach()

# Compile the queue on its own: these tests should not need audio, plugins,
# global library services, or the production precompiled header.
add_executable(musikcore_message_queue_test
  unit/musikcore/runtime/message-queue.cpp
  "${PROJECT_SOURCE_DIR}/src/musikcore/common/runtime/MessageQueue.cpp"
  "${PROJECT_SOURCE_DIR}/src/musikcore/common/runtime/Message.cpp")
target_include_directories(musikcore_message_queue_test PRIVATE
  "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/3rdparty/include")
target_link_libraries(musikcore_message_queue_test PRIVATE Threads::Threads)
set_target_properties(musikcore_message_queue_test PROPERTIES
  CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
  DISABLE_PRECOMPILE_HEADERS ON RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_dependencies(musikcube_unit_tests musikcore_message_queue_test)
foreach(case IN ITEMS registration_order filtered_removal unregister_during_dispatch
    reentrant_removal reentrant_handler destructor_cleanup delay_debounce broadcasts
    shared_payload_lifetime wait_wakeup wait_ready concurrent_posting)
  add_test(NAME musikcore.runtime.message_queue.${case} COMMAND musikcore_message_queue_test "${case}")
  set_tests_properties(musikcore.runtime.message_queue.${case} PROPERTIES LABELS "unit;musikcore;runtime" TIMEOUT 10)
endforeach()

add_executable(musikcore_playback_math_test unit/musikcore/playback-math.cpp)
target_include_directories(musikcore_playback_math_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_compile_features(musikcore_playback_math_test PRIVATE cxx_std_20)
set_target_properties(musikcore_playback_math_test PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_dependencies(musikcube_unit_tests musikcore_playback_math_test)
add_test(NAME musikcore.unit.playback_math COMMAND musikcore_playback_math_test)
set_tests_properties(musikcore.unit.playback_math PROPERTIES LABELS "unit;musikcore;playback")

add_executable(musikcore_subscriptions_test unit/musikcore/subscriptions.cpp)
target_include_directories(musikcore_subscriptions_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
target_compile_features(musikcore_subscriptions_test PRIVATE cxx_std_20)
target_link_libraries(musikcore_subscriptions_test PRIVATE musikcore_abi0 Threads::Threads)
set_target_properties(musikcore_subscriptions_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${MUSIKCORE_ABI0_OUTPUT_DIR}")
add_dependencies(musikcube_unit_tests musikcore_subscriptions_test)
add_test(NAME musikcore.unit.subscriptions COMMAND musikcore_subscriptions_test)
set_tests_properties(musikcore.unit.subscriptions PROPERTIES LABELS "unit;musikcore;playback;contract" TIMEOUT 10)

# declaration macros are shared by core and app owners; compile-time assertions
# guard their copy/move and constructor policies without loading either runtime.
add_executable(musikcube_special_members_test unit/common/special-members.cpp)
target_include_directories(musikcube_special_members_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
set_target_properties(musikcube_special_members_test PROPERTIES
  CXX_STANDARD 11 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_dependencies(musikcube_unit_tests musikcube_special_members_test)
add_test(NAME common.unit.special_members COMMAND musikcube_special_members_test)
set_tests_properties(common.unit.special_members PROPERTIES LABELS "unit;common;contract")

add_executable(musikcore_track_metadata_cache_test unit/musikcore/track-metadata-cache.cpp)
target_include_directories(musikcore_track_metadata_cache_test PRIVATE
  "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/include")
target_compile_features(musikcore_track_metadata_cache_test PRIVATE cxx_std_20)
target_link_libraries(musikcore_track_metadata_cache_test PRIVATE Threads::Threads)
set_target_properties(musikcore_track_metadata_cache_test PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_dependencies(musikcube_unit_tests musikcore_track_metadata_cache_test)
add_test(NAME musikcore.unit.track_metadata_cache COMMAND musikcore_track_metadata_cache_test)
set_tests_properties(musikcore.unit.track_metadata_cache PROPERTIES LABELS "unit;musikcore;library")

add_dependencies(musikcube_unit_tests musikcore_fixed_ring_queue_test)
