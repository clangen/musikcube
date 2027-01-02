# configure C++ support before adding targets, including the ABI-only build.
option(ENABLE_PCH "Precompile headers for musikcore, the TUI, AppKit and WTL" ON)

function(musikcube_precompile_headers target header)
  if(ENABLE_PCH)
    target_precompile_headers(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${PROJECT_SOURCE_DIR}/${header}>")
  endif()
endfunction()

# FreeBSD's libc++ 19 keeps C++20 std::jthread behind this flag.
if(CMAKE_SYSTEM_NAME STREQUAL "FreeBSD" AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fexperimental-library")
endif()

# check the compiler and its standard library together before staging dependencies.
# compile only so cross builds need neither a target runtime nor a working linker.
include(CheckCXXSourceCompiles)
function(musikcube_check_cxx20)
  set(CMAKE_CXX_STANDARD 20)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)
  set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
  if("cxx_std_20" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
    check_cxx_source_compiles([=[
      #include <algorithm>
      #include <source_location>
      #include <thread>
      int main() {
          std::jthread worker([](std::stop_token) {});
          const unsigned lines[] = { std::source_location::current().line() };
          return std::ranges::find(lines, 0u) == lines;
      }
    ]=] MUSIKCUBE_HAS_CXX20_LIBRARY)
  endif()
  if(NOT MUSIKCUBE_HAS_CXX20_LIBRARY)
    unset(MUSIKCUBE_HAS_CXX20_LIBRARY CACHE)
    message(FATAL_ERROR
      "musikcube requires C++20 with std::source_location, std::jthread and std::ranges::find. "
      "The check failed with ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION} (${CMAKE_CXX_COMPILER}). "
      "Select a newer compiler and standard library in a fresh build directory. "
      "See doc/build-standalone-unix.md for Debian instructions.")
  endif()
endfunction()

musikcube_check_cxx20()

# Move CMake's default exception mode into the target options so targets
# that need a different mode don't pass conflicting /EH switches to cl.
if(MSVC AND CMAKE_CXX_FLAGS MATCHES "(^| )[-/]EHsc( |$)")
  string(REGEX REPLACE "(^| )[-/]EHsc( |$)" " " CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
  add_compile_options("$<$<AND:$<COMPILE_LANGUAGE:CXX>,$<NOT:$<BOOL:$<TARGET_PROPERTY:MUSIKCUBE_CUSTOM_EH>>>>:/EHsc>")
endif()
