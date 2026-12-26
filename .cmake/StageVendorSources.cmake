include("${CMAKE_CURRENT_LIST_DIR}/StageSource.cmake")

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
