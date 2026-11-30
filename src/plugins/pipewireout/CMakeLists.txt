if (${ENABLE_PIPEWIRE} MATCHES "false")
  return()
endif()

find_package(PkgConfig)

pkg_check_modules(PIPEWIRE IMPORTED_TARGET libpipewire-0.3)

if (NOT DEFINED PIPEWIRE_LINK_LIBRARIES)
  return()
endif()

musikcube_add_plugin(pipewireout
  pipewireout_plugin.cpp
  PipeWireOut.cpp
)

target_compile_features(pipewireout PRIVATE cxx_std_20)
target_link_libraries(pipewireout PkgConfig::PIPEWIRE)

