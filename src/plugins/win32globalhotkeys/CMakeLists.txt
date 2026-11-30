musikcube_add_plugin(win32globalhotkeys
  win32globalhotkeys_plugin.cpp
)

target_link_libraries(win32globalhotkeys PRIVATE winmm)
