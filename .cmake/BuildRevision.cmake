# a source archive can be unpacked inside an unrelated repository.
set(revision unknown)
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../.git")
  execute_process(COMMAND git rev-parse --short=7 HEAD
    WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/.."
    OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE status ERROR_QUIET)
  if(status EQUAL 0 AND commit MATCHES "^[0-9a-f]+$")
    set(revision "${commit}")
  endif()
endif()

# only rewrite the header when the revision changes.
file(CONFIGURE OUTPUT "${OUTPUT}" CONTENT "#pragma once\n#define MUSIKCUBE_VERSION_COMMIT_HASH \"#@revision@\"\n")
