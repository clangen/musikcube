if(NOT APPLE)
  return()
endif()

find_library(CORE_FOUNDATION_LIBRARY CoreFoundation)
find_library(CORE_AUDIO_LIBRARY CoreAudio)
find_library(AUDIO_TOOLBOX_LIBRARY AudioToolbox)

mark_as_advanced(CORE_FOUNDATION_LIBRARY CORE_AUDIO_LIBRARY AUDIO_TOOLBOX_LIBRARY)

include(Sources.cmake)
musikcube_add_plugin(coreaudioout ${plugin_sources})
target_sources(coreaudioout PRIVATE MacOSAudioPlatform.cpp)

target_compile_features(coreaudioout PRIVATE cxx_std_20)

target_link_libraries(coreaudioout PRIVATE
  ${CORE_FOUNDATION_LIBRARY}
  ${CORE_AUDIO_LIBRARY}
  ${AUDIO_TOOLBOX_LIBRARY}
  Threads::Threads)
