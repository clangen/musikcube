macro(find_vendor_library target_var library_name)
    unset(${target_var} CACHE)
    unset(${target_var})
    find_library(${target_var} NAMES ${library_name} PATHS ${VENDOR_LINK_DIRECTORIES}
        NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH NO_CACHE REQUIRED)
    message(STATUS "[dependency-detection] ${BoldBlue}'${library_name}' library resolved to '${${target_var}}'${ColorReset}")
endmacro(find_vendor_library)

function(find_header header_name)
    # project and staged headers already have absolute paths outside the cross-toolchain sysroot.
    find_path(header_path "${header_name}" PATHS ${PROJECT_INCLUDE_DIRECTORIES} ${VENDOR_INCLUDE_DIRECTORIES}
        NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH NO_CACHE)
    if(NOT header_path)
        find_path(header_path "${header_name}" REQUIRED NO_CACHE)
    endif()
    message(STATUS "[dependency-detection] '${header_name}' resolved to '${header_path}'")
endfunction()

macro(find_library_and_header target_var library_name header_name)
    find_library(${target_var} NAMES ${library_name} NO_CACHE)
    message(STATUS "[dependency-detection] ${BoldBlue}'${library_name}' library resolved to '${${target_var}}'${ColorReset}")
    find_header(${header_name})
endmacro(find_library_and_header)

# a library search path does not add the corresponding headers to the compiler
# command. prefer the selected prefix over inherited system include directories.
function(find_plugin_dependency target variable library header)
    find_library(${variable} NAMES ${library} REQUIRED NO_CACHE)
    get_filename_component(library_dir "${${variable}}" DIRECTORY)
    find_path(${variable}_INCLUDE_DIR NAMES "${header}" HINTS "${library_dir}/../include" REQUIRED NO_CACHE)
    target_include_directories(${target} BEFORE PRIVATE "${${variable}_INCLUDE_DIR}")
    set(${variable} "${${variable}}" PARENT_SCOPE)
endfunction()
