message(STATUS "${BoldGreen}[standalone-build] ENABLED!${ColorReset}")
set(MUSIKCUBE_VENDOR_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/vendor" CACHE PATH "Standalone vendor directory")

list(
  PREPEND
  VENDOR_INCLUDE_DIRECTORIES
  "${MUSIKCUBE_VENDOR_ROOT}/bin/include"
  "${MUSIKCUBE_VENDOR_ROOT}/sysroot/usr/include")

list(
  PREPEND
  VENDOR_LINK_DIRECTORIES
  "${MUSIKCUBE_VENDOR_ROOT}/bin/lib"
  "${MUSIKCUBE_VENDOR_ROOT}/sysroot/usr/lib")

# GNU ld resolves indirect dependencies of libmusikcore before the runtime
# libraries are staged. Keep these directories out of the runtime search path.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  foreach(directory IN LISTS VENDOR_LINK_DIRECTORIES)
    add_link_options("LINKER:-rpath-link,${directory}")
  endforeach()
endif()

include_directories(SYSTEM ${MUSIKCUBE_DEPENDENCY_INCLUDE_DIRS})
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:${MUSIKCUBE_CXX_OPTIONS}>")
