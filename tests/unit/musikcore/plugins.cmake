add_executable(musikcore_local_file_source_test unit/musikcore/local-file-source.cpp
  "${PROJECT_SOURCE_DIR}/src/musikcore/io/LocalFileSource.cpp")
target_include_directories(musikcore_local_file_source_test PRIVATE "${PROJECT_SOURCE_DIR}/include" "${PROJECT_SOURCE_DIR}/src")
target_compile_features(musikcore_local_file_source_test PRIVATE cxx_std_20)
set_target_properties(musikcore_local_file_source_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_dependencies(musikcube_unit_tests musikcore_local_file_source_test)
add_test(NAME musikcore.unit.plugins.local_file_source COMMAND musikcore_local_file_source_test
  "${CMAKE_CURRENT_BINARY_DIR}/bin/local-source-runs")
set_tests_properties(musikcore.unit.plugins.local_file_source PROPERTIES LABELS "unit;musikcore;plugins;audio;contract")

add_executable(musikcore_audio_buffers_test unit/musikcore/audio-buffers.cpp
  "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/plugin/AudioScratchBuffers.cpp"
  "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/common/error.cpp")
target_include_directories(musikcore_audio_buffers_test PRIVATE
  "${PROJECT_SOURCE_DIR}/include" "${PROJECT_SOURCE_DIR}/src")
target_compile_features(musikcore_audio_buffers_test PRIVATE cxx_std_20)
set_target_properties(musikcore_audio_buffers_test PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_dependencies(musikcube_unit_tests musikcore_audio_buffers_test)
add_test(NAME musikcore.unit.plugins.audio_buffers COMMAND musikcore_audio_buffers_test)
set_tests_properties(musikcore.unit.plugins.audio_buffers PROPERTIES
  LABELS "unit;musikcore;plugins;audio;contract")

add_executable(musikcore_plugin_contract_headers_test unit/musikcore/plugin-contract-headers.c)
target_include_directories(musikcore_plugin_contract_headers_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
set_target_properties(musikcore_plugin_contract_headers_test PROPERTIES
  C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_dependencies(musikcube_unit_tests musikcore_plugin_contract_headers_test)
add_test(NAME musikcore.unit.plugins.contract_headers COMMAND musikcore_plugin_contract_headers_test)
set_tests_properties(musikcore.unit.plugins.contract_headers PROPERTIES
  LABELS "unit;musikcore;plugins;abi;contract")

# this executable has only public include paths and no core linkage: the C++
# plugin adapter must remain independently usable and strictly header-only.
add_executable(musikcore_output_adapter_test unit/musikcore/output-adapter.cpp)
target_include_directories(musikcore_output_adapter_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
target_compile_features(musikcore_output_adapter_test PRIVATE cxx_std_17)
set_target_properties(musikcore_output_adapter_test PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_dependencies(musikcube_unit_tests musikcore_output_adapter_test)
add_test(NAME musikcore.unit.plugins.output_adapter COMMAND musikcore_output_adapter_test)
set_tests_properties(musikcore.unit.plugins.output_adapter PROPERTIES
  LABELS "unit;musikcore;plugins;contract" TIMEOUT 15)

# separate sessions must not share the bootstrap host captured by an indexer source.
add_executable(musikcore_indexer_adapter_test unit/musikcore/indexer-adapter.cpp)
target_include_directories(musikcore_indexer_adapter_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
target_compile_features(musikcore_indexer_adapter_test PRIVATE cxx_std_17)
set_target_properties(musikcore_indexer_adapter_test PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_dependencies(musikcube_unit_tests musikcore_indexer_adapter_test)
add_test(NAME musikcore.unit.plugins.indexer_adapter COMMAND musikcore_indexer_adapter_test)
set_tests_properties(musikcore.unit.plugins.indexer_adapter PROPERTIES
  LABELS "unit;musikcore;plugins;contract" TIMEOUT 15)

# verify the public C++ remote helper without linking private core code.
add_executable(musikcore_playback_remote_adapter_test unit/musikcore/playback-remote-adapter.cpp)
target_include_directories(musikcore_playback_remote_adapter_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
target_compile_features(musikcore_playback_remote_adapter_test PRIVATE cxx_std_17)
set_target_properties(musikcore_playback_remote_adapter_test PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_dependencies(musikcube_unit_tests musikcore_playback_remote_adapter_test)
add_test(NAME musikcore.unit.plugins.playback_remote_adapter COMMAND musikcore_playback_remote_adapter_test)
set_tests_properties(musikcore.unit.plugins.playback_remote_adapter PROPERTIES
  LABELS "unit;musikcore;plugins" TIMEOUT 15)

# metadata callbacks cross the C boundary, including on allocation failure.
add_executable(musikcore_metadata_writer_test unit/musikcore/metadata-writer.cpp
  "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/common/error.cpp")
target_include_directories(musikcore_metadata_writer_test PRIVATE
  "${PROJECT_SOURCE_DIR}/include" "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/3rdparty/include")
target_compile_features(musikcore_metadata_writer_test PRIVATE cxx_std_20)
set_target_properties(musikcore_metadata_writer_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_dependencies(musikcube_unit_tests musikcore_metadata_writer_test)
add_test(NAME musikcore.unit.plugins.metadata_writer COMMAND musikcore_metadata_writer_test)
set_tests_properties(musikcore.unit.plugins.metadata_writer PROPERTIES LABELS "unit;musikcore;plugins;contract" TIMEOUT 15)
