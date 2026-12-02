musikcube_add_plugin(wasapiout
  WasapiOutput.cpp
  WasapiSharedRenderer.cpp
  WasapiExclusiveRenderer.cpp
  WasapiExclusiveFormat.cpp
  WasapiDevices.cpp
  plugin.cpp
)

target_link_libraries(wasapiout PRIVATE winmm)
