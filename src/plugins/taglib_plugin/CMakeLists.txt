musikcube_add_plugin(${tag_reader}
  taglib_plugin.cpp
  TaglibMetadataReader.cpp
)

if(WIN32)
  target_compile_definitions(${tag_reader} PRIVATE TAGLIB_STATIC)
  set_property(TARGET ${tag_reader} PROPERTY MUSIKCUBE_CUSTOM_EH ON)
  target_compile_options(${tag_reader} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:$<IF:$<CONFIG:Release>,/EHa,/EHsc>>")
elseif(BUILD_STANDALONE)
  find_vendor_library(LIBTAG tag)
  include_directories(BEFORE ${VENDOR_INCLUDE_DIRECTORIES})
else()
  find_plugin_dependency(${tag_reader} LIBTAG tag taglib/fileref.h)
endif()

target_link_libraries(${tag_reader} PRIVATE ${LIBTAG} ${LIBZ})

message(STATUS "[taglibmetadatareader] using ${LIBTAG}")
