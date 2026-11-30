musikcube_add_plugin(directsoundout
  DirectSoundOutput.cpp
  DirectSoundDevices.cpp
  plugin.cpp
)

target_link_libraries(directsoundout PRIVATE dsound dxguid)
