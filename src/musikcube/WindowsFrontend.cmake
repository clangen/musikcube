include(PDCursesSources.cmake)

# both frontends use wide-character PDCurses. the backend selection is compiled
# into the library, so each frontend needs its own build.
add_library(pdcurses_gui STATIC ${windows_pdcurses_sources})
add_library(pdcurses_console STATIC ${windows_pdcurses_sources})

foreach(target pdcurses_gui pdcurses_console)
  target_link_libraries(${target} PRIVATE musikcube_windows)
  target_compile_definitions(${target} PRIVATE PDC_DISABLE_MULTIBYTE PDC_FORCE_UTF8 PDC_WIDE)
endforeach()

target_compile_definitions(pdcurses_gui PRIVATE PDCURSES_WINGUI)
target_compile_definitions(pdcurses_console PRIVATE PDCURSES_WINCON)

# build the same application sources with the matching Windows subsystem and
# PDCurses backend for each executable.
set(windows_app_sources ${musikcube_sources}
  ../3rdparty/src/wcwidth.c
  cursespp/Win32Util.cpp
  musikcube.rc win32api.manifest)

add_executable(musikcube WIN32 ${windows_app_sources})
add_executable(musikcube-cmd ${windows_app_sources})

target_compile_definitions(musikcube PRIVATE PDCURSES_WINGUI)
target_compile_definitions(musikcube-cmd PRIVATE PDCURSES_WINCON)

target_link_libraries(musikcube PRIVATE pdcurses_gui)
target_link_libraries(musikcube-cmd PRIVATE pdcurses_console)

foreach(target musikcube musikcube-cmd)
  target_compile_features(${target} PRIVATE cxx_std_20)
  windows_project_sources(${target})

  target_include_directories(${target} PRIVATE . cursespp)
  musikcube_precompile_headers(${target} src/musikcube/stdafx.h)

  target_link_libraries(${target} PRIVATE musikcube_windows musikcore
    dwmapi windowsapp pdh psapi ws2_32 wldap32 comctl32 winmm)

  if(NOT MUSIKCORE_USE_WINDOWS_HTTP_CLIENT)
    target_link_libraries(${target} PRIVATE vendor::curl)
  endif()

  add_dependencies(${target} musikcube_runtime)
endforeach()
