# script/build-ios.js configures a separate build tree for each SDK. keep the
# device and simulator libraries separate even though both targets use arm64.
if(NOT MUSIKCORE_IOS_VENDOR OR NOT MUSIKCORE_IOS_PLATFORM OR NOT MUSIKCORE_IOS_LIBRARIES)
  message(FATAL_ERROR "Build the iOS SDK with node script/build-ios.js")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/frameworks")
set(VENDOR_INCLUDE_DIRECTORIES "${MUSIKCORE_IOS_VENDOR}/include")
set(VENDOR_LINK_DIRECTORIES "${MUSIKCORE_IOS_VENDOR}/lib")

include_directories(
  "${PROJECT_SOURCE_DIR}/include"
  "${PROJECT_SOURCE_DIR}/src"
  "${PROJECT_SOURCE_DIR}/src/3rdparty/include"
  "${asio_SOURCE_DIR}/asio/include"
)

add_compile_definitions(
  ASIO_STANDALONE
  BOOST_DATE_TIME_NO_LIB
  BOOST_REGEX_NO_LIB
  _WEBSOCKETPP_CPP11_TYPE_TRAITS_
  _WEBSOCKETPP_CPP11_RANDOM_DEVICE_
)

# the Unix recipes already built the vendor dylibs. generate their bundle
# metadata here so they use the same plist template as the CMake targets.
# the packaging step copies each dylib and rewrites its install name.
set(MACOSX_FRAMEWORK_BUNDLE_VERSION "${musikcube_VERSION}")
set(MACOSX_FRAMEWORK_SHORT_VERSION_STRING "${musikcube_VERSION}")

foreach(MACOSX_FRAMEWORK_NAME IN LISTS MUSIKCORE_IOS_LIBRARIES)
  set(MACOSX_FRAMEWORK_IDENTIFIER "org.musikcube.${MACOSX_FRAMEWORK_NAME}")
  configure_file(
    "${CMAKE_CURRENT_LIST_DIR}/IOSFramework.plist.in"
    "${MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY}/${MACOSX_FRAMEWORK_NAME}.framework/Info.plist"
  )
endforeach()

# the app embeds sibling frameworks and supplies the runtime search path.
# avoid recording paths into this build tree in the distributed binaries.
add_custom_target(ios_sdk)

function(ios_framework target name)
  string(REPLACE "_" "-" identifier "${name}")

  set_target_properties(${target} PROPERTIES
    FRAMEWORK TRUE
    OUTPUT_NAME "${name}"
    LIBRARY_OUTPUT_DIRECTORY "${MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY}"
    MACOSX_FRAMEWORK_INFO_PLIST "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/IOSFramework.plist.in"
    MACOSX_FRAMEWORK_IDENTIFIER "org.musikcube.${identifier}"
    MACOSX_FRAMEWORK_BUNDLE_VERSION "${musikcube_VERSION}"
    MACOSX_FRAMEWORK_SHORT_VERSION_STRING "${musikcube_VERSION}"
    SKIP_BUILD_RPATH TRUE
    INSTALL_NAME_DIR "@rpath"
    BUILD_WITH_INSTALL_NAME_DIR TRUE
  )

  target_link_options(${target} PRIVATE "LINKER:-dead_strip,-dead_strip_dylibs")
  add_dependencies(ios_sdk ${target})
endfunction()

# the remote library connection uses OpenSSL directly as well as through curl.
add_subdirectory(src/musikcore)

set(LIBCURL "${VENDOR_LINK_DIRECTORIES}/libcurl.dylib")
target_link_libraries(musikcore PRIVATE
  "${LIBCURL}"
  "${VENDOR_LINK_DIRECTORIES}/libssl.dylib"
  "${VENDOR_LINK_DIRECTORIES}/libcrypto.dylib"
)
ios_framework(musikcore musikcore_native)

# reuse the desktop plugin sources and export rules. the loader uses the
# musikcore_plugin_ prefix to skip unrelated frameworks in the app bundle.
set(plugins coreaudioout ffmpegdecoder httpdatastream)

foreach(plugin IN LISTS plugins)
  include("src/plugins/${plugin}/Sources.cmake")

  add_library(${plugin} SHARED ${plugin_sources})
  musikcube_apply_plugin_abi(${plugin})
  target_include_directories(${plugin} BEFORE PRIVATE ${VENDOR_INCLUDE_DIRECTORIES})
  ios_framework(${plugin} "musikcore_plugin_${plugin}")
endforeach()

# RemoteIO shares the audio unit implementation with macOS. iOS also needs
# an active playback session before the output can start.
target_sources(coreaudioout PRIVATE src/plugins/coreaudioout/IOSAudioPlatform.mm)
target_link_libraries(coreaudioout PRIVATE
  "-framework AudioToolbox"
  "-framework AVFAudio"
  "-framework Foundation"
)

foreach(component IN ITEMS avcodec avutil avformat swresample)
  target_link_libraries(ffmpegdecoder PRIVATE "${VENDOR_LINK_DIRECTORIES}/lib${component}-musikcube.dylib")
endforeach()

target_link_libraries(httpdatastream PRIVATE "${LIBCURL}")

# give the packager the exact set of enabled plugins. an incremental build
# directory can still contain frameworks from earlier configurations.
list(TRANSFORM plugins PREPEND "musikcore_plugin_")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/plugins.txt" CONTENT "$<JOIN:${plugins},\n>\n")
