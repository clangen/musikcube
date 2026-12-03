# these defaults apply only to targets created under the plugin directory.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${MUSIKCUBE_PLUGIN_OUTPUT_DIRECTORY}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${MUSIKCUBE_PLUGIN_OUTPUT_DIRECTORY}")
if(CMAKE_GENERATOR MATCHES "^Visual Studio")
  set(CMAKE_FOLDER plugins)
endif()

# the decoder and encoder use the same FFmpeg components and header layout.
add_library(musikcube_ffmpeg INTERFACE)

foreach(component IN ITEMS avcodec avutil avformat swresample)
  if(WIN32)
    set(library vendor::${component})
  elseif(BUILD_STANDALONE)
    find_vendor_library(library ${component}-musikcube)
  else()
    find_library(library NAMES ${component} REQUIRED NO_CACHE)
  endif()
  target_link_libraries(musikcube_ffmpeg INTERFACE ${library})
  unset(library)
endforeach()

if(BUILD_STANDALONE)
  target_include_directories(musikcube_ffmpeg BEFORE INTERFACE ${VENDOR_INCLUDE_DIRECTORIES})
elseif(NOT WIN32)
  # some distributions install the libav* headers under include/ffmpeg.
  find_path(FFMPEG_INCLUDE_DIR NAMES libavcodec/avcodec.h PATH_SUFFIXES ffmpeg REQUIRED)
endif()

function(musikcube_link_ffmpeg target)
  if(NOT WIN32 AND NOT BUILD_STANDALONE)
    # direct includes precede those inherited from an interface target. put the selected
    # FFmpeg ahead of generic include paths that may contain a different installation.
    target_include_directories(${target} BEFORE PRIVATE "${FFMPEG_INCLUDE_DIR}")
  endif()
  target_link_libraries(${target} PRIVATE musikcube_ffmpeg)
endfunction()

# preserve the installed Windows plugin filenames and their build target names.
if(WIN32)
  set(tag_reader taglib_plugin)
  set(openmpt_decoder libopenmptdecoder)

  foreach(plugin IN ITEMS asioout cddadecoder directsoundout wasapiout win32globalhotkeys win32gdivis)
    musikcube_visit_plugin(${plugin})
  endforeach()
else()
  set(tag_reader taglibreader)
  set(openmpt_decoder openmptdecoder)

  foreach(plugin IN ITEMS alsaout coreaudioout pipewireout portaudioout pulseout sndioout macosmediakeys mpris)
    musikcube_visit_plugin(${plugin})
  endforeach()
endif()

foreach(plugin IN ITEMS taglib_plugin libopenmptdecoder nullout server httpdatastream ffmpegdecoder gmedecoder stockencoders supereqdsp projectm)
  musikcube_visit_plugin(${plugin})
endforeach()
