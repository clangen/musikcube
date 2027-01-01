set (DAEMON_SRCS
  ./main.cpp
  ./daemon.cpp
  ./lock.cpp
  ./loop.cpp
  ./ipc.cpp
)

set(musikcube_INSTALL_DIR ${HOMEBREW_PREFIX})
if (NOT DEFINED musikcube_INSTALL_DIR)
	set(musikcube_INSTALL_DIR ${CMAKE_INSTALL_PREFIX})
endif()

configure_file("musikcubed.in" "musikcubed" @ONLY)
add_executable(musikcubed ${DAEMON_SRCS})

target_include_directories(musikcubed BEFORE PRIVATE ${VENDOR_INCLUDE_DIRECTORIES} "${PROJECT_SOURCE_DIR}/src/musikcube")

if (${BUILD_STANDALONE} MATCHES "true")
  find_vendor_library(EVLIB libev.a)
else()
  # pkgsrc installs libev under include/ev and lib/ev within its prefix.
  find_library(EVLIB NAMES ev PATH_SUFFIXES ev REQUIRED)
  find_path(LIBEV_INCLUDE_DIR NAMES ev++.h PATH_SUFFIXES ev REQUIRED)
  target_include_directories(musikcubed BEFORE PRIVATE "${LIBEV_INCLUDE_DIR}")
endif()

target_link_libraries(musikcubed PRIVATE musikcore ${EVLIB})
