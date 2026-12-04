include(Sources.cmake)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SIZEOF_VOID_P EQUAL 4)
  # The file source selects the 64-bit libc interfaces before including system headers.
  set_source_files_properties(io/LocalFileSource.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
endif()

include_directories(
  .
  ..
  ../3rdparty/include
  "${kissfft_SOURCE_DIR}"
  "${kissfft_SOURCE_DIR}/tools"
  ../3rdparty/include/md5
  "${sqlean_SOURCE_DIR}/src"
  "${sqlite_SOURCE_DIR}/sqlite"
)

add_library(musikcore_objects OBJECT ${musikcore_sources}
  "${sqlean_SOURCE_DIR}/src/unicode/extension.c"
  "${sqlite_SOURCE_DIR}/sqlite/sqlite3.c"
  "${kissfft_SOURCE_DIR}/kiss_fft.c"
  "${kissfft_SOURCE_DIR}/tools/kiss_fftr.c"
  ../3rdparty/src/md5.c)

set_target_properties(musikcore_objects PROPERTIES POSITION_INDEPENDENT_CODE ON)
musikcore_add_api_impl(musikcore_objects "${CMAKE_CURRENT_SOURCE_DIR}/api-impl/sdk/remote-session.cpp")
target_compile_features(musikcore_objects PRIVATE cxx_std_20)
target_link_libraries(musikcore_objects PRIVATE ${MUSIKCORE_PLATFORM_LIBRARIES})
target_include_directories(musikcore_objects BEFORE PRIVATE ${VENDOR_INCLUDE_DIRECTORIES})

set_source_files_properties("${sqlean_SOURCE_DIR}/src/unicode/extension.c" PROPERTIES COMPILE_DEFINITIONS SQLITE_CORE)

if(WIN32)
  target_compile_definitions(musikcore_objects PRIVATE _CRT_SECURE_NO_DEPRECATE SQLITE_THREADSAFE)
  windows_project_sources(musikcore_objects)
endif()

add_library(musikcore SHARED $<TARGET_OBJECTS:musikcore_objects>)
set_target_properties(musikcore PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY}")
target_include_directories(musikcore PUBLIC "${PROJECT_SOURCE_DIR}/include")
target_compile_definitions(musikcore INTERFACE MC_USING_SHARED)
target_link_libraries(musikcore PRIVATE ${MUSIKCORE_PLATFORM_LIBRARIES} Threads::Threads)

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/api-impl/exports.txt" public_exports)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/api-impl/exports.txt")
musikcube_restrict_exports(musikcore ${public_exports})

if(BUILD_TESTING)
    # internal tests link these same objects without widening the installed ABI.
    add_library(musikcore_internal STATIC $<TARGET_OBJECTS:musikcore_objects>)
    target_compile_features(musikcore_internal INTERFACE cxx_std_20)
    target_include_directories(musikcore_internal PUBLIC "${PROJECT_SOURCE_DIR}/include")
    target_link_libraries(musikcore_internal PUBLIC ${MUSIKCORE_PLATFORM_LIBRARIES} Threads::Threads)
endif()

musikcube_precompile_headers(musikcore_objects src/musikcore/pch.hpp)
