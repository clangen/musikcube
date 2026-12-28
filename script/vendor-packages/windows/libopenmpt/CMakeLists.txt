cmake_minimum_required(VERSION 3.21)
project(openmpt LANGUAGES CXX)

# build the library and its embedded sample decoders without the tracker UI.
file(GLOB_RECURSE sources "${UPSTREAM}/common/*.cpp" "${UPSTREAM}/soundbase/*.cpp"
  "${UPSTREAM}/sounddsp/*.cpp" "${UPSTREAM}/soundlib/*.cpp")
file(GLOB api "${UPSTREAM}/libopenmpt/*.cpp")
add_library(openmpt STATIC ${sources} ${api})
target_compile_options(openmpt PRIVATE /Zc:preprocessor)
target_compile_features(openmpt PRIVATE cxx_std_17)
target_compile_definitions(openmpt PRIVATE UNICODE _UNICODE LIBOPENMPT_BUILD MPT_WITH_MPG123 MPT_WITH_OGG
  MPT_WITH_VORBIS MPT_WITH_VORBISFILE MPT_WITH_ZLIB _CRT_SECURE_NO_WARNINGS)
target_include_directories(openmpt PRIVATE "${CMAKE_INSTALL_PREFIX}/include" "${UPSTREAM}"
  "${UPSTREAM}/src" "${UPSTREAM}/build/svn_version" "${UPSTREAM}/common"
  "${UPSTREAM}/soundbase" "${UPSTREAM}/soundlib" "${UPSTREAM}/sounddsp" "${UPSTREAM}/libopenmpt")
install(TARGETS openmpt ARCHIVE DESTINATION lib)
file(GLOB headers "${UPSTREAM}/libopenmpt/*.h" "${UPSTREAM}/libopenmpt/*.hpp")
list(FILTER headers EXCLUDE REGEX "_(internal|impl)\\.hpp$")
install(FILES ${headers} DESTINATION include/libopenmpt)
