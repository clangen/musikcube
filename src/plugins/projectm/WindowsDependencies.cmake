# the visualizer normally uses vendored projectM. a patched installation can
# supply replacement headers and the Release library.
windows_vendor_library(projectm projectM-4 projectM-4D)

set(MUSIKCUBE_PROJECTM_ROOT "" CACHE PATH "Optional patched projectM installation")
if(MUSIKCUBE_PROJECTM_ROOT)
  if(NOT EXISTS "${MUSIKCUBE_PROJECTM_ROOT}/lib/libprojectM-4.lib" OR
     NOT EXISTS "${MUSIKCUBE_PROJECTM_ROOT}/include/projectM-4/projectM.h")
    message(FATAL_ERROR "MUSIKCUBE_PROJECTM_ROOT must contain the projectM library and headers")
  endif()
  set_target_properties(vendor::projectm PROPERTIES
    IMPORTED_LOCATION_RELEASE "${MUSIKCUBE_PROJECTM_ROOT}/lib/libprojectM-4.lib")
endif()

windows_vendor_library(projectm_eval projectM-eval projectM-evalD)
windows_vendor_library(projectm_eel projectM-eel projectM-eelD)
windows_vendor_library(glew glew32 glew32D)
windows_vendor_library(sdl2 SDL2 SDL2D)

set(PROJECTM_IMGUI_DIR "${windows_vendor}/include/projectm-imgui")
set(PROJECTM_PRESETS_DIR "${windows_vendor}/share/projectM")

if(NOT EXISTS "${PROJECTM_IMGUI_DIR}/imgui.cpp" OR NOT EXISTS "${PROJECTM_PRESETS_DIR}/README.md")
  message(FATAL_ERROR "Missing projectM assets. Run node script/build-vendor-libraries.js first.")
endif()

set(PROJECTM_LIBRARY vendor::projectm)
set(PROJECTM_SDL_LIBRARY vendor::sdl2)
set(PROJECTM_OPENGL_LIBRARY opengl32)
set(PROJECTM_SDL_INCLUDE_DIR "${windows_vendor}/include")
set(PROJECTM_INCLUDE_DIR "${MUSIKCUBE_PROJECTM_ROOT}/include")

if(NOT MUSIKCUBE_PROJECTM_ROOT)
  set(PROJECTM_INCLUDE_DIR "${windows_vendor}/include")
endif()
