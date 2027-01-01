include(Sources.cmake)
include_directories("${PROJECT_SOURCE_DIR}/src/musikcube")

if(WIN32)
  include(WindowsFrontend.cmake)
else()
  include(UnixFrontend.cmake)
endif()
