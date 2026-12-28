include("${CMAKE_CURRENT_LIST_DIR}/StageSource.cmake")

stage_source(asio)

stage_source(wintls)

# v130 supplies both FFT sources used by the visualizer.
stage_source(kissfft)

# preserve control-character replacement and iterator support.
stage_source(utfcpp utfcpp-2.3.4.patch)

# preserve standalone Asio and C++20 compatibility and lock reads of the buffered amount.
stage_source(websocketpp websocketpp-0.8.2.patch)

stage_source(json)

stage_source(sqlite)

# 0.21.3 contains the Unicode extension embedded in each library connection.
stage_source(sqlean)
