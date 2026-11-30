musikcube_add_plugin(win32gdivis SAMPLE
  GdiVis.cpp
  MemoryDC.cpp
)

target_compile_definitions(win32gdivis PRIVATE "$<$<CONFIG:Debug>:DEBUG>")

target_link_libraries(win32gdivis PRIVATE shlwapi)
