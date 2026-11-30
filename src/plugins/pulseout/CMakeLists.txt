find_library(LIBPULSE pulse)

if ("${LIBPULSE}" STREQUAL "LIBPULSE-NOTFOUND")
  return()
endif()

musikcube_add_plugin(pulseout
  pulseout_plugin.cpp
  PulseOut.cpp
)

target_compile_features(pulseout PRIVATE cxx_std_20)

target_link_libraries(pulseout ${LIBPULSE})
