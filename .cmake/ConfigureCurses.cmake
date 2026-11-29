# the vendored ncurses recipe installs curses.h and panel.h directly under include/.
if(
    NO_NCURSESW OR
    MUSIKCUBE_FLAT_CURSES_HEADERS OR
    BUILD_STANDALONE MATCHES "true" OR
    EXISTS "/etc/arch-release" OR EXISTS "/etc/manjaro-release" OR
    CMAKE_SYSTEM_NAME MATCHES "FreeBSD" OR
    CMAKE_SYSTEM_NAME MATCHES "OpenBSD" OR
    CMAKE_SYSTEM_NAME MATCHES "DragonFly" OR
    CMAKE_SYSTEM_NAME MATCHES "Haiku"
)
  add_definitions (-DNO_NCURSESW)
endif()
