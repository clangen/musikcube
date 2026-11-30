set(core_fixture_library musikcore)
set(windows_test_ssl)
if(WIN32 AND NOT MUSIKCORE_USE_ASIO_WINTLS)
  set(windows_test_ssl vendor::ssl vendor::crypto)
endif()

if(TARGET musikcore_internal)
  set(core_fixture_library musikcore_internal)
endif()

add_executable(musikcube_seed_library seed-library.cpp host-wakeup.cpp)
target_compile_features(musikcube_seed_library PRIVATE cxx_std_17)
target_link_libraries(musikcube_seed_library PRIVATE musikcore Threads::Threads)

if(WIN32)
  target_link_libraries(musikcube_seed_library PRIVATE musikcube_windows ${windows_test_ssl} pdh psapi ws2_32 wldap32 comctl32)
  add_dependencies(musikcube_seed_library musikcube_runtime)
else()
  foreach(plugin IN ITEMS taglibreader ffmpegdecoder)
    if(TARGET ${plugin})
      add_dependencies(musikcube_seed_library ${plugin})
    endif()
  endforeach()
endif()

# Keep the seeder available independently; everything below is test-only.
if(NOT BUILD_TESTING)
  return()
endif()

set(isolated_test_command "${MUSIKCORE_TEST_NODE}" "${PROJECT_SOURCE_DIR}/tests/scripts/run-isolated-test.js"
  "${CMAKE_CURRENT_BINARY_DIR}/bin/isolated")

# production suites register here after the application and optional plugin targets exist.
include("${CMAKE_CURRENT_LIST_DIR}/../integration/performance/benchmarks.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../integration/transport/network-tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../integration/library/playlist-tests.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/../integration/api/production-tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../integration/transport/pcm-tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../integration/musikcore/managed-playback-tests.cmake")

if(WIN32)
  include("${CMAKE_CURRENT_LIST_DIR}/../integration/binary/windows-dlls.cmake")
  include("${CMAKE_CURRENT_LIST_DIR}/../ui/windows.cmake")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/../ui/production-tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../integration/transport/uri-tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../integration/musikcore/runtime-tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../integration/plugins/codec-indexer-tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../integration/plugins/windows-audio-tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../integration/binary/production-tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../integration/plugins/provider-tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../integration/plugins/apple-audio-tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../integration/plugins/dsp-analyzer-tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../integration/plugins/remote-tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../integration/plugins/unix-audio-tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../integration/transport/output-timing-tests.cmake")
