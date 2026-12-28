cmake_minimum_required(VERSION 3.21)
project(glew LANGUAGES C)

add_library(glew32s STATIC "${UPSTREAM}/src/glew.c")
target_compile_definitions(glew32s PRIVATE GLEW_STATIC GLEW_NO_GLU)
target_include_directories(glew32s PRIVATE "${UPSTREAM}/include")
install(TARGETS glew32s ARCHIVE DESTINATION lib)
install(DIRECTORY "${UPSTREAM}/include/GL" DESTINATION include)
