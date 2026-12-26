set(windows_pdcurses_sources
  "${pdcurses_SOURCE_DIR}/pdcurses/addch.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/addchstr.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/addstr.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/attr.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/beep.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/bkgd.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/border.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/clear.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/color.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/debug.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/delch.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/deleteln.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/getch.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/getstr.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/getyx.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/inch.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/inchstr.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/initscr.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/inopts.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/insch.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/insstr.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/instr.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/kernel.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/keyname.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/mouse.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/move.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/outopts.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/overlay.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/pad.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/panel.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/printw.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/refresh.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/scanw.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/scroll.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/scr_dump.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/slk.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/termattr.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/touch.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/util.c"
  "${pdcurses_SOURCE_DIR}/pdcurses/window.c"
)

# compile each executable with its own static windows backend.
function(add_windows_pdcurses target backend)
  set(backend_dir "${pdcurses_SOURCE_DIR}/${backend}")
  add_library(${target} STATIC ${windows_pdcurses_sources}
    "${backend_dir}/pdcclip.c"
    "${backend_dir}/pdcdisp.c"
    "${backend_dir}/pdcgetsc.c"
    "${backend_dir}/pdckbd.c"
    "${backend_dir}/pdcscrn.c"
    "${backend_dir}/pdcsetsc.c"
    "${backend_dir}/pdcutil.c")
  target_include_directories(${target} PUBLIC "${pdcurses_SOURCE_DIR}")
  target_link_libraries(${target} PRIVATE musikcube_windows)
  target_compile_definitions(${target} PRIVATE PDC_DISABLE_MULTIBYTE PDC_FORCE_UTF8 PDC_WIDE)

  if(backend STREQUAL "wingui")
    target_sources(${target} PRIVATE "${backend_dir}/directwrite.cpp")
    target_compile_definitions(${target} PRIVATE PDC_WINGUI_DIRECTWRITE)
    target_link_libraries(${target} PRIVATE dwrite usp10)
  endif()
endfunction()
