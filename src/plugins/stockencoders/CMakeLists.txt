musikcube_add_plugin(stockencoders
  main.cpp
  LameEncoder.cpp
  FfmpegEncoder.cpp
)

if(WIN32)
  set(MP3LAME vendor::lame vendor::mpghip)
elseif(BUILD_STANDALONE)
  find_vendor_library(MP3LAME mp3lame)
else()
  find_plugin_dependency(stockencoders MP3LAME mp3lame lame/lame.h)
endif()

musikcube_link_ffmpeg(stockencoders)
target_link_libraries(stockencoders PRIVATE ${MP3LAME})

if(MSVC)
  target_compile_definitions(stockencoders PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
  target_compile_options(stockencoders PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/sdl>")
endif()
