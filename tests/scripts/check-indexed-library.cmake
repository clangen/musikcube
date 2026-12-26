# Index generated media so these cases cover production tag readers and schema,
# rather than only the small hand-written databases in API tests.
if(DEFINED SEED_SECONDS)
  set(seed_duration --seconds "${SEED_SECONDS}")
endif()
if(DEFINED MPRIS_RUNTIME_TEST)
  set(seed_duration --seconds 30)
  set(seed_metadata --embedded-artwork)
endif()
if(BACKEND_PARITY)
  set(seed_metadata --embedded-lyrics)
endif()
if(DEFINED READ_SEED)
  file(READ "${READ_SEED}" database)
else()
  execute_process(COMMAND "${NODE}" "${SEED_SCRIPT}" ${seed_duration} ${seed_metadata} --indexer "${INDEXER}" "${BUILD_DIR}"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error
    OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "Could not seed the test library (${status})\n${output}\n${error}")
  endif()
  string(REGEX MATCH "[^\r\n]+$" database "${output}")
endif()

if(NOT EXISTS "${database}")
  message(FATAL_ERROR "Fixture database missing: ${database}")
endif()
get_filename_component(directory "${database}" DIRECTORY)
get_filename_component(config_directory "${directory}/../.." ABSOLUTE)
set(media_directory "${config_directory}/media")

if(DEFINED WRITE_SEED)
  file(WRITE "${WRITE_SEED}" "${database}")
  return()
endif()
if(DEFINED READ_SEED)
  # Copy settings and SQLite files for each process. The indexed media paths
  # still point to the original fixture's read-only WAV files.
  file(RELATIVE_PATH relative_database "${config_directory}" "${database}")
  string(RANDOM LENGTH 16 suffix)
  set(case_directory "${BUILD_DIR}/tests/bin/library-fixtures/library-${suffix}")
  file(MAKE_DIRECTORY "${case_directory}")
  file(COPY "${config_directory}/musikcube" DESTINATION "${case_directory}")
  set(config_directory "${case_directory}")
  set(database "${config_directory}/${relative_database}")
  get_filename_component(directory "${database}" DIRECTORY)
endif()

# Each selected case gets its own library and process so an earlier assertion
# cannot hide a later contract or leak settings into another test.
if(DEFINED ISOLATED_CONTEXTS)
  set(second "${config_directory}/second")
  # committed tracks can still be in the write-ahead log after indexing.
  file(COPY "${directory}/" DESTINATION "${second}")
  execute_process(COMMAND "${NODE}" "${ISOLATED_RUNNER}"
    "${BUILD_DIR}/tests/bin/isolated" "${ISOLATED_CONTEXTS}" --stage
    --config-root "${config_directory}" "${directory}" "${second}" RESULT_VARIABLE status)
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "Isolated context test failed (${status}) in ${config_directory}")
  endif()
elseif(DEFINED INSTALLED_SDK_SOURCE)
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${BUILD_DIR}" "-DSOURCE=${INSTALLED_SDK_SOURCE}"
    "-DLIBRARY_DIRECTORY=${directory}" "-DMEDIA_DIRECTORY=${media_directory}" "-DINSTALLED_TEST_PLUGIN=${INSTALLED_TEST_PLUGIN}"
    "-DINSTALLED_SERVER_PLUGIN=${INSTALLED_SERVER_PLUGIN}"
    "-DTEST_CONFIG=${TEST_CONFIG}"
    "-DNODE=${NODE}" "-DREMOTE_TEST=${REMOTE_TEST}" "-DCONSUMER_SANITIZERS=${CONSUMER_SANITIZERS}"
    -P "${CMAKE_CURRENT_LIST_DIR}/check-installed-core.cmake"
    RESULT_VARIABLE status)
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "Installed SDK test failed (${status}); fixture: ${directory}")
  endif()
elseif(DEFINED MANAGED_RUNTIME_TEST)
  if(PLAYBACK_ONLY)
    list(APPEND managed_runtime_options --playback-only)
  endif()
  if(DEFINED EQUALIZER_PLUGIN)
    set(managed_runtime_plugins --plugin "${EQUALIZER_PLUGIN}")
    list(APPEND managed_runtime_options --check-equalizer)
  endif()
  if(DEFINED SERVER_PLUGIN)
    list(APPEND managed_runtime_plugins --plugin "${SERVER_PLUGIN}")
    list(APPEND managed_runtime_options --check-server)
  endif()
  if(DEFINED HTTP_DATASTREAM_PLUGIN)
    list(APPEND managed_runtime_plugins --plugin "${HTTP_DATASTREAM_PLUGIN}")
    list(APPEND managed_runtime_options --check-remote-audio)
  endif()
  if(DEFINED ENCODER_PLUGIN)
    list(APPEND managed_runtime_plugins --plugin "${ENCODER_PLUGIN}")
    list(APPEND managed_runtime_options "--transcode=${TRANSCODE_FORMAT}")
    if(RANGE_FALLBACK)
      # Exercise the persisted server-plugin setting before the runtime reads it.
      file(WRITE "${config_directory}/musikcube/plugin_remoteserver.json"
        [=[{"transcoder_synchronous_fallback":true}]=])
      list(APPEND managed_runtime_options --range-fallback)
    elseif(NO_TRANSCODE_CACHE)
      list(APPEND managed_runtime_options --no-transcode-cache)
    endif()
    if(SYNCHRONOUS_TRANSCODE)
      list(APPEND managed_runtime_options --synchronous-transcode)
    endif()
  endif()
  execute_process(COMMAND "${NODE}" "${ISOLATED_RUNNER}"
    "${BUILD_DIR}/tests/bin/isolated" "${MANAGED_RUNTIME_TEST}" --stage
    --locale "${CMAKE_CURRENT_LIST_DIR}/../../src/musikcube/tui/data/locales/en_US.json"
    --headless-output "${NULL_OUTPUT}" ${managed_runtime_plugins}
    --config-root "${config_directory}" ${managed_runtime_options}
    RESULT_VARIABLE status)
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "Managed runtime test failed (${status}); fixture: ${directory}")
  endif()
elseif(DEFINED MPRIS_RUNTIME_TEST)
  execute_process(COMMAND "${NODE}" "${ISOLATED_RUNNER}"
    "${BUILD_DIR}/tests/bin/isolated" "${MPRIS_RUNTIME_TEST}" --stage
    --headless-output "${NULL_OUTPUT}" --plugin "${MPRIS_PLUGIN}"
    --config-root "${config_directory}"
    RESULT_VARIABLE status)
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "MPRIS runtime test failed (${status}); fixture: ${directory}")
  endif()
elseif(DEFINED PLUGIN_PLAYBACK_TEST)
  execute_process(COMMAND "${NODE}" "${ISOLATED_RUNNER}"
    "${BUILD_DIR}/tests/bin/isolated" "${PLUGIN_PLAYBACK_TEST}" --stage
    --headless-output "${NULL_OUTPUT}" "${media_directory}/01-morning.wav"
    RESULT_VARIABLE status)
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "Plugin playback failed (${status}); fixture: ${directory}")
  endif()
elseif(DEFINED WRAPPER_CASE)
  if(WRAPPER_PRODUCTION)
    execute_process(COMMAND "${NODE}" "${ISOLATED_RUNNER}"
      "${BUILD_DIR}/tests/bin/isolated" "${PRODUCTION_TEST}" --stage
      --config-root "${config_directory}" "${directory}" --case "${WRAPPER_CASE}" "${media_directory}"
      RESULT_VARIABLE status)
  else()
    execute_process(COMMAND "${CPP_TEST}" "${directory}" --case "${WRAPPER_CASE}"
      RESULT_VARIABLE status)
  endif()
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "Wrapper case ${WRAPPER_CASE} failed (${status}); fixture: ${directory}")
  endif()
elseif(BACKEND_PARITY)
  execute_process(COMMAND "${NODE}" "${ISOLATED_RUNNER}"
    "${BUILD_DIR}/tests/bin/isolated" "${REMOTE_TEST}" --stage
    --config-root "${config_directory}" --parity "${database}" RESULT_VARIABLE status)
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "Local/loopback parity failed (${status}); fixture: ${directory}")
  endif()
else()
  # Both golden paths cross the real shared boundary against indexed media.
  foreach(example IN ITEMS C_EXAMPLE CPP_EXAMPLE)
    execute_process(COMMAND "${${example}}" "${directory}" RESULT_VARIABLE status)
    if(NOT status STREQUAL "0")
      message(FATAL_ERROR "${example} failed (${status}); fixture: ${directory}")
    endif()
  endforeach()
  execute_process(COMMAND "${QUERY_TEST}" --indexed "${directory}" RESULT_VARIABLE status)
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "Indexed C query failed (${status}); fixture: ${directory}")
  endif()
endif()
