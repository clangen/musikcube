cmake_minimum_required(VERSION 3.21)

set(MUSIKCUBE_ASIO_STAGE "${CMAKE_CURRENT_LIST_DIR}/../build/asio-sources")

function(stage_asio_source name url revision)
  set(destination "${MUSIKCUBE_ASIO_STAGE}/${name}")
  if(IS_DIRECTORY "${destination}")
    return()
  endif()

  file(MAKE_DIRECTORY "${MUSIKCUBE_ASIO_STAGE}")
  file(LOCK "${MUSIKCUBE_ASIO_STAGE}/${name}.lock" GUARD FUNCTION)
  if(IS_DIRECTORY "${destination}")
    return()
  endif()

  find_package(Git REQUIRED)
  set(temporary "${destination}.tmp")
  file(REMOVE_RECURSE "${temporary}")
  message(STATUS "Staging ${name} at ${revision}")
  execute_process(
    COMMAND "${GIT_EXECUTABLE}" clone --quiet --no-checkout "${url}" "${temporary}"
    COMMAND_ERROR_IS_FATAL ANY)
  execute_process(
    COMMAND "${GIT_EXECUTABLE}" -C "${temporary}" checkout --quiet --detach "${revision}"
    COMMAND_ERROR_IS_FATAL ANY)
  file(RENAME "${temporary}" "${destination}")
endfunction()

stage_asio_source(asio https://github.com/chriskohlhoff/asio.git
  231cb29bab30f82712fcd54faaea42424cc6e710)

stage_asio_source(asio-wintls https://github.com/laudrup/boost-wintls.git
  679630e59fd40871bbdf4553308880db60e6d3d0)

if(WIN32 AND NOT CMAKE_SCRIPT_MODE_FILE)
  # the windows clean script keeps the generated solution. reconfigure on the
  # next build if it removed either source directory.
  file(GLOB staged_asio_directories CONFIGURE_DEPENDS
    "${MUSIKCUBE_ASIO_STAGE}/asio" "${MUSIKCUBE_ASIO_STAGE}/asio-wintls")
endif()
