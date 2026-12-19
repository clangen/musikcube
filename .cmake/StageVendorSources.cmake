cmake_minimum_required(VERSION 3.21)

set(stage_root "${CMAKE_CURRENT_LIST_DIR}/../build/third-party")
set(patch_root "${CMAKE_CURRENT_LIST_DIR}/../src/3rdparty/patches")

function(stage_source name method url pin)
  set(patch "${ARGV4}")
  set(destination "${stage_root}/${name}-${pin}")
  if(patch)
    file(SHA256 "${patch_root}/${patch}" digest)
    string(SUBSTRING "${digest}" 0 12 suffix)
    string(APPEND destination "-${suffix}")
    if(NOT CMAKE_SCRIPT_MODE_FILE)
      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${patch_root}/${patch}")
    endif()
  endif()

  set(${name}_SOURCE_DIR "${destination}" PARENT_SCOPE)
  if(WIN32 AND NOT CMAKE_SCRIPT_MODE_FILE)
    # regenerate the retained windows solution after the clean script removes sources.
    file(GLOB staged_directory CONFIGURE_DEPENDS "${destination}")
  endif()
  if(IS_DIRECTORY "${destination}")
    return()
  endif()

  file(MAKE_DIRECTORY "${stage_root}")
  file(LOCK "${stage_root}/${name}.lock" GUARD FUNCTION)
  if(IS_DIRECTORY "${destination}")
    return()
  endif()

  message(STATUS "Staging ${name}")
  set(temporary "${destination}.tmp")
  file(REMOVE_RECURSE "${temporary}")
  if(method STREQUAL "git")
    find_package(Git REQUIRED)
    # retry network failures without reusing a partial clone.
    foreach(attempt RANGE 1 3)
      execute_process(
        COMMAND "${GIT_EXECUTABLE}" clone --quiet --no-checkout --config core.autocrlf=false "${url}" "${temporary}"
        RESULT_VARIABLE result)
      if(result STREQUAL "0")
        break()
      endif()
      file(REMOVE_RECURSE "${temporary}")
      if(attempt EQUAL 3)
        message(FATAL_ERROR "Could not clone ${name} after ${attempt} attempts (${result})")
      endif()
      message(STATUS "Retrying clone of ${name} after attempt ${attempt} failed")
      execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep "${attempt}")
    endforeach()
    execute_process(
      COMMAND "${GIT_EXECUTABLE}" -C "${temporary}" checkout --quiet --detach "${pin}"
      COMMAND_ERROR_IS_FATAL ANY)
    if(patch)
      execute_process(
        COMMAND "${GIT_EXECUTABLE}" -C "${temporary}" apply --whitespace=nowarn "${patch_root}/${patch}"
        COMMAND_ERROR_IS_FATAL ANY)
    endif()
  elseif(method STREQUAL "header")
    file(MAKE_DIRECTORY "${temporary}/nlohmann")
    file(DOWNLOAD "${url}" "${temporary}/nlohmann/json.hpp" EXPECTED_HASH "SHA256=${pin}" TLS_VERIFY ON)
  elseif(method STREQUAL "amalgamation")
    file(MAKE_DIRECTORY "${temporary}")
    file(DOWNLOAD "${url}" "${temporary}/sqlite.zip" EXPECTED_HASH "SHA256=${pin}" TLS_VERIFY ON)
    file(ARCHIVE_EXTRACT INPUT "${temporary}/sqlite.zip" DESTINATION "${temporary}")
    get_filename_component(archive_name "${url}" NAME_WE)
    file(RENAME "${temporary}/${archive_name}" "${temporary}/sqlite")
    file(REMOVE "${temporary}/sqlite.zip")
  else()
    message(FATAL_ERROR "Unknown source staging method: ${method}")
  endif()
  file(RENAME "${temporary}" "${destination}")
endfunction()

stage_source(asio git https://github.com/chriskohlhoff/asio.git
  231cb29bab30f82712fcd54faaea42424cc6e710)

  stage_source(wintls git https://github.com/laudrup/boost-wintls.git
  679630e59fd40871bbdf4553308880db60e6d3d0)

# v130 supplies both FFT sources used by the visualizer.
stage_source(kissfft git https://github.com/mborgerding/kissfft.git
  918336beac80868ad3011cb283063bb224e3e5da)

# preserve control-character replacement and iterator support.
stage_source(utfcpp git https://github.com/nemtrif/utfcpp.git
  735b8b73738054e234177c534d92b6c6f32c5a1e utfcpp-2.3.4.patch)

# preserve standalone Asio and C++20 compatibility and lock reads of the buffered amount.
stage_source(websocketpp git https://github.com/zaphoyd/websocketpp.git
  56123c87598f8b1dd471be83ca841ceae07f95ba websocketpp-0.8.2.patch)

stage_source(json header https://raw.githubusercontent.com/nlohmann/json/v3.12.0/single_include/nlohmann/json.hpp
  aaf127c04cb31c406e5b04a63f1ae89369fccde6d8fa7cdda1ed4f32dfc5de63)

stage_source(sqlite amalgamation https://www.sqlite.org/2022/sqlite-amalgamation-3390000.zip
  35109dd6e4f062f4d76b48bd7614eec35abae9d2da70351c7ef936876b064b5f)

# 0.21.3 contains the Unicode extension embedded in each library connection.
stage_source(sqlean git https://github.com/nalgeon/sqlean.git
  61100a8a6920e7d399be9dfccfa8e6baed949ea3)
