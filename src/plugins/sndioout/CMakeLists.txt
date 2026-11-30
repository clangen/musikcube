find_library(LIBSNDIO sndio)

if ("${LIBSNDIO}" STREQUAL "LIBSNDIO-NOTFOUND")
  return()
endif()

include(CheckSymbolExists)
include(CMakePushCheckState)
cmake_push_check_state(RESET)
set(CMAKE_REQUIRED_LIBRARIES "${LIBSNDIO}")
check_symbol_exists(sio_flush "sndio.h" MUSIKCUBE_SNDIO_HAS_FLUSH)
cmake_pop_check_state()
musikcube_add_c_plugin(sndioout plugin.cpp SndioOut.cpp)
target_compile_features(sndioout PRIVATE cxx_std_20)
target_compile_definitions(sndioout PRIVATE
  MUSIKCUBE_SNDIO_HAS_FLUSH=$<BOOL:${MUSIKCUBE_SNDIO_HAS_FLUSH}>)
target_link_libraries(sndioout ${LIBSNDIO})
