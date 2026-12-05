musikcube_add_plugin(server
  BlockingTranscoder.cpp
  HttpServer.cpp
  main.cpp
  WebSocketJson.cpp
  ServerMedia.cpp
  Snapshots.cpp
  Transcoder.cpp
  TranscodingAudioDataStream.cpp
  Util.cpp
  WebSocketServer.cpp
  WebSocketServerLibrary.cpp
  WebSocketServerLibraryBrowse.cpp
  WebSocketServerPlayback.cpp
  WebSocketServerPlaylists.cpp
  WebSocketServerTracks.cpp
)

target_include_directories(server BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/include")
target_include_directories(server BEFORE PRIVATE ${VENDOR_INCLUDE_DIRECTORIES})
target_include_directories(server PRIVATE "${PROJECT_SOURCE_DIR}/include")

if(WIN32)
  target_compile_definitions(server PRIVATE MHD_W32LIB BUILDING_MHD_LIB)
  set(EXTRA_LIBS ws2_32)
elseif(BUILD_STANDALONE)
  find_vendor_library(LIBMICROHTTPD microhttpd)
else()
  if (APPLE)
    find_library(LIBGNUTLS NAMES gnutls)
    set(EXTRA_LIBS "${LIBGNUTLS}")
  endif()
  find_library_and_header(LIBMICROHTTPD microhttpd microhttpd.h)
endif()

message(STATUS "[server] using " ${LIBMICROHTTPD} ", " ${LIBZ})

target_link_libraries(server PRIVATE musikcore ${LIBZ} ${LIBMICROHTTPD} ${EXTRA_LIBS})

if(MSVC)
  target_compile_definitions(server PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
  target_compile_options(server PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/sdl>")
endif()
