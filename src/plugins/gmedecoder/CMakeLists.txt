if(NOT GME)
  if (BUILD_STANDALONE)
    find_vendor_library(GME gme)
  else()
    find_library(GME NAMES gme)
  endif()
endif()

if (NOT GME)
  return()
endif()

musikcube_add_plugin(gmedecoder
  plugin.cpp
  GmeDecoder.cpp
  IndexerPlugin.cpp
  GmeIndexerSource.cpp
)

target_link_libraries(gmedecoder PRIVATE ${GME})

if (BUILD_STANDALONE)
  target_include_directories(gmedecoder BEFORE PRIVATE ${VENDOR_INCLUDE_DIRECTORIES})
endif()

target_compile_definitions(gmedecoder PRIVATE HAVE_STDINT_H)

if(WIN32)
  target_link_libraries(gmedecoder PRIVATE vendor::zlib)
  target_compile_definitions(gmedecoder PRIVATE NOMINMAX)
endif()
