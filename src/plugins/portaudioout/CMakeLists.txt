find_library(LIBPORTAUDIO portaudio)

if(LIBPORTAUDIO)
  get_filename_component(PORTAUDIO_LIBRARY_DIR "${LIBPORTAUDIO}" DIRECTORY)
  find_path(PORTAUDIO_INCLUDE_DIR portaudio.h HINTS "${PORTAUDIO_LIBRARY_DIR}/../include")
endif()

if(NOT LIBPORTAUDIO OR NOT PORTAUDIO_INCLUDE_DIR)
  return()
endif()

musikcube_add_plugin(portaudioout
  portaudioout_plugin.cpp
  PortAudioOut.cpp
)

target_compile_features(portaudioout PRIVATE cxx_std_20)
target_include_directories(portaudioout PRIVATE "${PORTAUDIO_INCLUDE_DIR}")
target_link_libraries(portaudioout PRIVATE ${LIBPORTAUDIO} Threads::Threads)

message(STATUS "[portaudioout] using ${LIBPORTAUDIO}")
