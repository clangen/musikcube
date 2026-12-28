cmake_minimum_required(VERSION 3.21)
project(lame LANGUAGES C)

# the encoder uses the MSVC configuration without the optional mpg123 decoder.
configure_file("${UPSTREAM}/configMS.h" config.h COPYONLY)
file(GLOB sources "${UPSTREAM}/libmp3lame/*.c")
add_library(libmp3lame STATIC ${sources} "${UPSTREAM}/libmp3lame/vector/xmm_quantize_sub.c")
target_compile_definitions(libmp3lame PRIVATE HAVE_CONFIG_H _CRT_SECURE_NO_WARNINGS)
target_include_directories(libmp3lame PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${UPSTREAM}"
  "${UPSTREAM}/include" "${UPSTREAM}/libmp3lame")
install(TARGETS libmp3lame ARCHIVE DESTINATION lib)
install(FILES "${UPSTREAM}/include/lame.h" DESTINATION include/lame)
