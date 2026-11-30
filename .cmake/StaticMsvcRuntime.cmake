# apply before project() so compiler checks and every target, including tests
# and plugins, use /MTd in Debug and /MT in other MSVC configurations.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
