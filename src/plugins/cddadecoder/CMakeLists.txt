musikcube_add_plugin(cddadecoder
  CddaStream.cpp
  CddaPcmDecoder.cpp
  CddaIndexer.cpp
  CddaMetadata.cpp
  CddaMediaMonitor.cpp
  plugin.cpp
)

target_link_libraries(cddadecoder PRIVATE bcrypt)

if(NOT MUSIKCORE_USE_WINDOWS_HTTP_CLIENT)
  target_link_libraries(cddadecoder PRIVATE vendor::curl)
endif()
