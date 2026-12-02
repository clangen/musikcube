option(MUSIKCUBE_ENABLE_ASIO "Build the Windows ASIO output plugin" ON)
if(NOT MUSIKCUBE_ENABLE_ASIO)
  return()
endif()

set(asio_sdk "${PROJECT_SOURCE_DIR}/src/3rdparty/asio-sdk")
musikcube_add_plugin(asioout
  AsioDevices.cpp
  AsioOutput.cpp
  AsioPcm.cpp
  plugin.cpp
)
target_include_directories(asioout SYSTEM PRIVATE "${asio_sdk}/common")
target_link_libraries(asioout PRIVATE ole32 advapi32 user32)

install(FILES "${asio_sdk}/COPYING" "${asio_sdk}/LICENSE.txt"
  DESTINATION bin/licenses/asio COMPONENT musikcorePlugins)
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE.txt" DESTINATION bin COMPONENT musikcorePlugins)
