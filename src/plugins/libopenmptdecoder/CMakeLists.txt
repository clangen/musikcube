if(NOT LIBOPENMPT)
  if (BUILD_STANDALONE)
    find_vendor_library(LIBOPENMPT openmpt)
  else()
    find_library(LIBOPENMPT NAMES openmpt)
  endif()
endif()

if (NOT LIBOPENMPT)
  return()
endif()

musikcube_add_plugin(${openmpt_decoder}
  plugin.cpp
  OpenMptDecoder.cpp
  Utility.cpp
  IndexerPlugin.cpp
  OpenMptIndexerSource.cpp
)

target_link_libraries(${openmpt_decoder} PRIVATE ${LIBOPENMPT})

if (BUILD_STANDALONE)
  target_include_directories(${openmpt_decoder} BEFORE PRIVATE ${VENDOR_INCLUDE_DIRECTORIES})
endif()

if(WIN32)
  target_link_libraries(${openmpt_decoder} PRIVATE vendor::mpg123 vendor::vorbisfile vendor::vorbis vendor::ogg vendor::zlib shlwapi)
elseif(NOT BUILD_STANDALONE)
  find_library(LIBMPG123 NAMES mpg123)
  find_library(LIBZ NAMES z)
  target_link_libraries(${openmpt_decoder} PRIVATE ${LIBMPG123} ${LIBZ})
endif()

if(MSVC)
  target_compile_definitions(${openmpt_decoder} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()
