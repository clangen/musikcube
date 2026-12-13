cmake_minimum_required(VERSION 3.16)
project(musikcore_examples LANGUAGES C CXX)

find_package(musikcore CONFIG REQUIRED)
find_package(Threads REQUIRED)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

foreach(language IN ITEMS c cpp)
  foreach(example IN ITEMS query queue player engine)
    add_executable(${example}_${language} core-${example}.${language})
    target_link_libraries(${example}_${language} PRIVATE musikcore::musikcore Threads::Threads)
  endforeach()
endforeach()

add_executable(remote_c core-remote.c)
target_link_libraries(remote_c PRIVATE musikcore::musikcore Threads::Threads)

add_executable(settings_cpp core-settings.cpp)
target_link_libraries(settings_cpp PRIVATE musikcore::musikcore Threads::Threads)

add_executable(index_cpp core-index.cpp)
target_link_libraries(index_cpp PRIVATE musikcore::musikcore Threads::Threads)

add_executable(audio_cpp core-audio.cpp)
target_link_libraries(audio_cpp PRIVATE musikcore::musikcore Threads::Threads)
