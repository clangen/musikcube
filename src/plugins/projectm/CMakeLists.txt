if(WIN32)
  include(WindowsDependencies.cmake)
  set(preset_destination bin/plugins/projectM)
elseif(APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
  include(UnixDependencies.cmake)
  if(projectm_unavailable)
    return()
  endif()
  set(preset_destination share/musikcube/plugins/projectM)
else()
  return()
endif()

set(PROJECTM_RENDERER_SOURCES
  "${PROJECTM_IMGUI_DIR}/imgui.cpp"
  "${PROJECTM_IMGUI_DIR}/imgui_draw.cpp"
  "${PROJECTM_IMGUI_DIR}/imgui_tables.cpp"
  "${PROJECTM_IMGUI_DIR}/imgui_widgets.cpp"
  "${PROJECTM_IMGUI_DIR}/backends/imgui_impl_sdl2.cpp"
  "${PROJECTM_IMGUI_DIR}/backends/imgui_impl_opengl3.cpp"
)

if(APPLE)
  musikcube_add_plugin(projectm
    plugin.cpp
    macos.cpp
  )
  add_executable(projectm_helper
    helper.cpp
    ${PROJECTM_RENDERER_SOURCES}
  )
  # keep the imported SDL headers ahead of any Homebrew SDL installation.
  set_target_properties(projectm_helper PROPERTIES
    NO_SYSTEM_FROM_IMPORTED YES
    OUTPUT_NAME musikcube-projectm
    RUNTIME_OUTPUT_DIRECTORY "${MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY}/plugins")
  target_compile_features(projectm_helper PRIVATE cxx_std_20)
  target_compile_definitions(projectm_helper PRIVATE SDL_MAIN_HANDLED PROJECTM_STATIC_DEFINE)
  target_include_directories(projectm_helper BEFORE PRIVATE "${PROJECTM_INCLUDE_DIR}" "${PROJECTM_SDL_INCLUDE_DIR}"
    "${PROJECTM_SDL_INCLUDE_DIR}/SDL2" "${PROJECTM_IMGUI_DIR}")
  target_link_libraries(projectm_helper PRIVATE "${PROJECTM_LIBRARY}" "${PROJECTM_SDL_LIBRARY}"
    "${PROJECTM_OPENGL_LIBRARY}" ${CMAKE_DL_LIBS} Threads::Threads)
  add_dependencies(projectm projectm_helper)
  install(TARGETS projectm_helper RUNTIME DESTINATION share/musikcube/plugins COMPONENT musikcorePlugins)
else()
  musikcube_add_plugin(projectm
    plugin.cpp
    linux.cpp
    ${PROJECTM_RENDERER_SOURCES}
  )
endif()

if(WIN32)
  target_compile_definitions(projectm PRIVATE GLEW_STATIC NOMINMAX _CRT_SECURE_NO_WARNINGS)
  target_link_libraries(projectm PRIVATE vendor::projectm_eval vendor::projectm_eel vendor::glew imm32 version winmm setupapi)
endif()

target_compile_features(projectm PRIVATE cxx_std_20)
target_compile_definitions(projectm PRIVATE PROJECTM_STATIC_DEFINE)
target_include_directories(projectm BEFORE PRIVATE "${PROJECTM_INCLUDE_DIR}" "${PROJECTM_SDL_INCLUDE_DIR}"
  "${PROJECTM_SDL_INCLUDE_DIR}/SDL2" "${PROJECTM_IMGUI_DIR}" "${PROJECTM_X11_INCLUDE_DIR}"
  ${MUSIKCUBE_DEPENDENCY_INCLUDE_DIRS})
if(NOT APPLE)
  target_link_libraries(projectm PRIVATE "${PROJECTM_LIBRARY}" "${PROJECTM_SDL_LIBRARY}" "${PROJECTM_OPENGL_LIBRARY}" ${CMAKE_DL_LIBS} Threads::Threads)
endif()

# refresh the extra collection even when the vendor bundle is cached and
# the plugin itself does not need to relink.
find_program(PROJECTM_NODE NAMES node REQUIRED)
set(preset_work "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/projectM-presets/$<CONFIG>")
add_custom_target(projectm_presets
  COMMAND "${PROJECTM_NODE}" "${PROJECT_SOURCE_DIR}/script/shared/stage-projectm-presets.js"
    "${preset_work}" "${PROJECTM_PRESETS_DIR}" "$<TARGET_FILE_DIR:projectm>"
  COMMENT "Staging projectM presets"
  VERBATIM)
add_dependencies(projectm projectm_presets)

install(DIRECTORY "${preset_work}/assets/" DESTINATION "${preset_destination}" COMPONENT musikcorePlugins)
