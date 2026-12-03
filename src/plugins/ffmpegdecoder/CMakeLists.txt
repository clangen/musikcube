musikcube_add_plugin(ffmpegdecoder
  plugin.cpp
  FfmpegDecoder.cpp
)

musikcube_link_ffmpeg(ffmpegdecoder)

if(MSVC)
  target_compile_definitions(ffmpegdecoder PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()
