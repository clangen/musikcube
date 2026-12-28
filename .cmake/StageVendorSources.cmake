include("${CMAKE_CURRENT_LIST_DIR}/StageSource.cmake")

stage_source(asio)

stage_source(wintls)

stage_source(kissfft)

stage_source(utfcpp)

# preserve standalone Asio and C++20 compatibility and lock reads of the buffered amount.
stage_source(websocketpp websocketpp-0.8.2.patch)

stage_source(json)

stage_source(sqlite)

# 0.28.5 is the last release with unicode_init and the Unicode NOCASE collation.
stage_source(sqlean)
