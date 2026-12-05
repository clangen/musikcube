cmake_minimum_required(VERSION 3.16)
include("${CMAKE_CURRENT_LIST_DIR}/../../../.cmake/StaticMsvcRuntime.cmake")
project(musikcore_external_provider LANGUAGES C CXX)
include("${CMAKE_CURRENT_LIST_DIR}/../../../.cmake/RestrictExports.cmake")

# obtain public include paths from the relocated package, without linking it.
find_package(musikcore CONFIG REQUIRED)
get_target_property(public_headers musikcore::musikcore INTERFACE_INCLUDE_DIRECTORIES)
add_library(library_backend_fixture MODULE library-backend.c)
musikcube_restrict_exports(library_backend_fixture mc_plugin_get_api)
target_include_directories(library_backend_fixture PRIVATE ${public_headers})
target_compile_definitions(library_backend_fixture PRIVATE MC_BUILDING_PLUGIN)
set_target_properties(library_backend_fixture PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)

add_library(provider_fixture MODULE provider.c)
musikcube_restrict_exports(provider_fixture mc_plugin_get_api)
target_include_directories(provider_fixture PRIVATE ${public_headers})
target_compile_definitions(provider_fixture PRIVATE MC_BUILDING_PLUGIN)
set_target_properties(provider_fixture PROPERTIES
  C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF
  C_VISIBILITY_PRESET hidden SUFFIX "${CMAKE_SHARED_LIBRARY_SUFFIX}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/artifact-$<CONFIG>.txt"
  CONTENT "$<TARGET_FILE:provider_fixture>")

# rebuild the production C++ output using only relocated SDK headers. the
# generated C tables must not need private includes or link to musikcore.
find_package(Threads REQUIRED)
add_library(output_fixture MODULE "${OUTPUT_SOURCE}")
musikcube_restrict_exports(output_fixture mc_plugin_get_api)
target_include_directories(output_fixture PRIVATE ${public_headers})
target_compile_definitions(output_fixture PRIVATE MC_BUILDING_PLUGIN)
target_compile_features(output_fixture PRIVATE cxx_std_17)
target_link_libraries(output_fixture PRIVATE Threads::Threads)
set_target_properties(output_fixture PROPERTIES CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON SUFFIX "${CMAKE_SHARED_LIBRARY_SUFFIX}")

file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/output-artifact-$<CONFIG>.txt"
  CONTENT "$<TARGET_FILE:output_fixture>")

# compile the media fixture as an external C decoder against installed headers.
add_library(decoder_fixture MODULE byte-decoder.c)
musikcube_restrict_exports(decoder_fixture mc_plugin_get_api)
target_include_directories(decoder_fixture PRIVATE ${public_headers})
target_compile_definitions(decoder_fixture PRIVATE MC_BUILDING_PLUGIN)
if(MSVC)
  target_compile_options(decoder_fixture PRIVATE /experimental:c11atomics)
endif()
set_target_properties(decoder_fixture PROPERTIES
  C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF
  C_VISIBILITY_PRESET hidden SUFFIX "${CMAKE_SHARED_LIBRARY_SUFFIX}")

file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/decoder-artifact-$<CONFIG>.txt"
  CONTENT "$<TARGET_FILE:decoder_fixture>")

add_executable(decoder_consumer decoder-consumer.cpp ../host-wakeup.cpp)
target_compile_features(decoder_consumer PRIVATE cxx_std_17)
if(CONSUMER_SANITIZERS)
  target_compile_options(decoder_consumer PRIVATE "$<$<CONFIG:Debug>:-fsanitize=${CONSUMER_SANITIZERS}>")
  target_link_options(decoder_consumer PRIVATE "$<$<CONFIG:Debug>:-fsanitize=${CONSUMER_SANITIZERS}>")
endif()
target_link_libraries(decoder_consumer PRIVATE musikcore::musikcore Threads::Threads)

file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/decoder-consumer-$<CONFIG>.txt"
  CONTENT "$<TARGET_FILE:decoder_consumer>")

# application consumers and providers are independently rebuilt against the
# relocated package. the controller symbols belong only to the test fixture.
foreach(kind IN ITEMS encoder application_media)
  if(kind STREQUAL "encoder")
    set(fixture_source byte-encoder.c)
  else()
    set(fixture_source application-media.cpp)
  endif()

  add_library(${kind}_fixture MODULE "${fixture_source}")
  target_include_directories(${kind}_fixture PRIVATE ${public_headers})
  target_compile_definitions(${kind}_fixture PRIVATE MC_BUILDING_PLUGIN)
  target_compile_features(${kind}_fixture PRIVATE cxx_std_20)
  target_link_libraries(${kind}_fixture PRIVATE Threads::Threads)
  set_target_properties(${kind}_fixture PROPERTIES
    C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF
    C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON SUFFIX "${CMAKE_SHARED_LIBRARY_SUFFIX}")

  file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${kind}-artifact-$<CONFIG>.txt"
    CONTENT "$<TARGET_FILE:${kind}_fixture>")
endforeach()

add_executable(media_consumer ../../integration/binary/consumer/media.c
  ../../integration/binary/consumer/media.cpp ../media-test.cpp)
target_include_directories(media_consumer PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(media_consumer PRIVATE musikcore::musikcore Threads::Threads ${CMAKE_DL_LIBS})
set_target_properties(media_consumer PROPERTIES
  C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF
  CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
if(CONSUMER_SANITIZERS)
  target_compile_options(media_consumer PRIVATE "$<$<CONFIG:Debug>:-fsanitize=${CONSUMER_SANITIZERS}>")
  target_link_options(media_consumer PRIVATE "$<$<CONFIG:Debug>:-fsanitize=${CONSUMER_SANITIZERS}>")
endif()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/media-consumer-$<CONFIG>.txt"
  CONTENT "$<TARGET_FILE:media_consumer>")
