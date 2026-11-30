musikcube_add_plugin(httpdatastream
  httpdatastream_plugin.cpp
  HttpDataStream.cpp
  LruDiskCache.cpp
)

target_compile_features(httpdatastream PRIVATE cxx_std_20)

if (${BUILD_STANDALONE} MATCHES "true")
  include_directories(BEFORE ${VENDOR_INCLUDE_DIRECTORIES})
endif()

if(WIN32)
  target_link_libraries(httpdatastream PRIVATE shlwapi)
endif()

target_link_libraries(httpdatastream PRIVATE ${LIBCURL})
