# configure C++ support before adding targets, including the ABI-only build.
option(ENABLE_PCH "Precompile C++ headers for musikcore and the TUI" ON)

function(musikcube_precompile_headers target header)
  if(ENABLE_PCH)
    target_precompile_headers(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${PROJECT_SOURCE_DIR}/${header}>")
  endif()
endfunction()

# FreeBSD's libc++ 19 keeps C++20 std::jthread behind this flag.
if(CMAKE_SYSTEM_NAME STREQUAL "FreeBSD" AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fexperimental-library")
endif()
