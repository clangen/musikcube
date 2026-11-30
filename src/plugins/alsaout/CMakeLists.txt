find_library(LIBASOUND asound)

if ("${LIBASOUND}" STREQUAL "LIBASOUND-NOTFOUND")
  return()
endif()

musikcube_add_plugin(alsaout
  alsaout_plugin.cpp
  AlsaOut.cpp
)

target_compile_features(alsaout PRIVATE cxx_std_20)
target_link_libraries(alsaout ${LIBASOUND})
