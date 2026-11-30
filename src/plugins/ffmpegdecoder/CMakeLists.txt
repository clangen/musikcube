musikcube_add_plugin(ffmpegdecoder
  plugin.cpp
  FfmpegDecoder.cpp
)

target_link_libraries(ffmpegdecoder PRIVATE musikcube_ffmpeg)

if(MSVC)
  target_compile_definitions(ffmpegdecoder PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()
