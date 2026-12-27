# older regular builds cached /bin and could pick up unrelated SDL headers.
if(PROJECTM_ARTIFACT_ROOT STREQUAL "/bin")
  unset(PROJECTM_ARTIFACT_ROOT CACHE)
  unset(PROJECTM_SDL_INCLUDE_DIR CACHE)
endif()

# regular builds can use the staged visualizer without switching the rest
# of the application to standalone dependencies.
if(NOT MUSIKCUBE_VENDOR_ROOT)
  set(MUSIKCUBE_VENDOR_ROOT "${PROJECT_SOURCE_DIR}/vendor")
endif()
set(PROJECTM_ARTIFACT_ROOT "${MUSIKCUBE_VENDOR_ROOT}/bin" CACHE PATH "projectM dependency prefix")

set(projectm_include_paths "${PROJECTM_ARTIFACT_ROOT}/include" ${VENDOR_INCLUDE_DIRECTORIES})
set(projectm_library_paths "${PROJECTM_ARTIFACT_ROOT}/lib" ${VENDOR_LINK_DIRECTORIES})

find_path(PROJECTM_INCLUDE_DIR projectM-4/projectM.h
  PATHS ${projectm_include_paths} NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
find_path(PROJECTM_SDL_INCLUDE_DIR SDL2/SDL.h
  PATHS ${projectm_include_paths} NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
find_path(PROJECTM_IMGUI_DIR imgui.cpp
  PATHS ${projectm_include_paths} PATH_SUFFIXES projectm-imgui
  NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
find_path(PROJECTM_PRESETS_DIR README.md
  PATHS "${PROJECTM_ARTIFACT_ROOT}/share/projectM" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)

set(projectm_dependencies
  PROJECTM_INCLUDE_DIR
  PROJECTM_LIBRARY
  PROJECTM_SDL_INCLUDE_DIR
  PROJECTM_SDL_LIBRARY
  PROJECTM_IMGUI_DIR
  PROJECTM_PRESETS_DIR
  PROJECTM_OPENGL_LIBRARY)

if(APPLE)
  find_package(SDL2 CONFIG QUIET PATHS "${PROJECTM_ARTIFACT_ROOT}/lib/cmake/SDL2" NO_DEFAULT_PATH)
  if(TARGET SDL2::SDL2-static)
    set(PROJECTM_SDL_LIBRARY SDL2::SDL2-static)
  endif()
  find_library(PROJECTM_OPENGL_LIBRARY OpenGL)
else()
  find_path(PROJECTM_X11_INCLUDE_DIR X11/Xlib.h
    PATHS ${MUSIKCUBE_DEPENDENCY_INCLUDE_DIRS} ${VENDOR_INCLUDE_DIRECTORIES})
  list(APPEND projectm_dependencies PROJECTM_X11_INCLUDE_DIR)
  find_library(PROJECTM_SDL_LIBRARY NAMES libSDL2.a
    PATHS ${projectm_library_paths} NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
  find_library(PROJECTM_OPENGL_LIBRARY NAMES GL PATHS ${VENDOR_LINK_DIRECTORIES})
endif()

if(BUILD_STANDALONE)
  find_library(PROJECTM_LIBRARY NAMES libprojectM-4.a
    PATHS ${projectm_library_paths} NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
  if(PROJECTM_LIBRARY AND NOT PROJECTM_LIBRARY MATCHES "\\.a$")
    message(FATAL_ERROR "The standalone projectM plugin requires the static projectM library")
  endif()
else()
  find_library(PROJECTM_LIBRARY NAMES projectM-4 HINTS ${projectm_library_paths})
endif()

set(projectm_missing)
foreach(dependency IN LISTS projectm_dependencies)
  if(NOT ${dependency})
    list(APPEND projectm_missing "${dependency}")
  endif()
endforeach()

if(projectm_missing)
  list(JOIN projectm_missing ", " missing)
  set(reason "[projectM] missing ${missing} (PROJECTM_ARTIFACT_ROOT=${PROJECTM_ARTIFACT_ROOT})")
  if(BUILD_STANDALONE)
    message(FATAL_ERROR "${reason}")
  endif()
  message(STATUS "${reason}")
  set(projectm_unavailable TRUE)
endif()
