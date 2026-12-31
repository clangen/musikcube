set(musikcube_INSTALL_DIR ${HOMEBREW_PREFIX})
if (NOT DEFINED musikcube_INSTALL_DIR)
    set(musikcube_INSTALL_DIR ${CMAKE_INSTALL_PREFIX})
endif()

configure_file("musikcube.in" "musikcube" @ONLY)

set(terminal_output cursespp/RawOutputUnix.cpp cursespp/AnsiFrame.cpp)
add_executable(musikcube ${musikcube_sources} ${terminal_output} stdafx.cpp)
add_definitions(-DNCURSES_WIDECHAR)

if (${BUILD_STANDALONE} MATCHES "true")
    # ensures the curses app uses our local copy of `terminfo`
    add_definitions(-DBUILD_STANDALONE)
endif()

target_include_directories(musikcube BEFORE PRIVATE ${VENDOR_INCLUDE_DIRECTORIES})

if (BUILD_STANDALONE)
  find_vendor_library(LIBNCURSES libncursesw.a)
  find_vendor_library(LIBPANEL libpanelw.a)
  set(LIBTINFO "")
else()
  if (DISABLE_WIDE_NCURSES_LIB_SUFFIXES OR (APPLE AND ENABLE_MACOS_SYSTEM_NCURSES) OR CMAKE_SYSTEM_NAME STREQUAL "DragonFly")
    set(CURSES_LIBRARY_NAME ncurses)
    set(PANEL_LIBRARY_NAME panel)
  else()
    set(CURSES_LIBRARY_NAME ncursesw)
    set(PANEL_LIBRARY_NAME panelw)
  endif()

  if (APPLE AND NOT DEFINED ENV{NIX_CC} AND NOT ENABLE_MACOS_SYSTEM_NCURSES)
    set(CURSES_LIBRARY_NAME "lib${CURSES_LIBRARY_NAME}.a")
    set(PANEL_LIBRARY_NAME "lib${PANEL_LIBRARY_NAME}.a")
  endif()
  if (NOT APPLE AND NOT CMAKE_SYSTEM_NAME MATCHES "OpenBSD|Haiku")
    if (CURSES_LIBRARY_NAME STREQUAL "ncursesw")
      # gentoo ships separate narrow and wide terminfo libraries.
      find_library(LIBTINFO NAMES tinfow tinfo)
    else()
      find_library(LIBTINFO NAMES tinfo)
    endif()
  elseif (NOT APPLE)
    set(LIBTINFO "")
  endif()
  find_library(LIBNCURSES NAMES ${CURSES_LIBRARY_NAME} PATHS ${VENDOR_LINK_DIRECTORIES})
  find_library(LIBPANEL NAMES ${PANEL_LIBRARY_NAME} PATHS ${VENDOR_LINK_DIRECTORIES})
endif()

message(STATUS "[musikcube] using libncurses at: " ${LIBNCURSES})
message(STATUS "[musikcube] using libpanel at: " ${LIBPANEL})

target_link_libraries(musikcube ${MUSIKCORE_PLATFORM_LIBRARIES} ${LIBPANEL} ${LIBNCURSES} ${LIBTINFO} musikcore)

musikcube_precompile_headers(musikcube src/musikcube/tui/stdafx.h)

if(BUILD_TESTING)
  set_property(SOURCE cursespp/Screen.cpp APPEND PROPERTY COMPILE_DEFINITIONS MUSIKCUBE_TEST_PTY)

  add_executable(musikcube_cursespp_test EXCLUDE_FROM_ALL
    "${PROJECT_SOURCE_DIR}/tests/ui/cursespp.cpp"
    cursespp/App.cpp cursespp/Colors.cpp cursespp/IMouseHandler.cpp cursespp/LayoutBase.cpp
    cursespp/OverlayStack.cpp cursespp/RawOutputWindow.cpp ${terminal_output}
    cursespp/Screen.cpp cursespp/Text.cpp cursespp/Window.cpp)
  target_include_directories(musikcube_cursespp_test BEFORE PRIVATE ${VENDOR_INCLUDE_DIRECTORIES})
  target_link_libraries(musikcube_cursespp_test PRIVATE
    ${MUSIKCORE_PLATFORM_LIBRARIES} ${LIBPANEL} ${LIBNCURSES} ${LIBTINFO} musikcore)
  musikcube_precompile_headers(musikcube_cursespp_test src/musikcube/tui/stdafx.h)

  add_executable(musikcube_abi_search_pilot EXCLUDE_FROM_ALL pilot/TrackSearch.cpp)
  target_include_directories(musikcube_abi_search_pilot PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/cursespp" "${PROJECT_SOURCE_DIR}/src" ${VENDOR_INCLUDE_DIRECTORIES})
  target_link_libraries(musikcube_abi_search_pilot PRIVATE
    musikcore_cpp_abi0 ${LIBNCURSES} ${LIBTINFO})
  set_target_properties(musikcube_abi_search_pilot PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${MUSIKCORE_ABI0_OUTPUT_DIR}")
endif()
