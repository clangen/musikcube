#!/bin/sh
cd "$(dirname "$0")/.." || exit 1
make clean 2> /dev/null
rm -rf bin 2> /dev/null
# removing build also clears both staged clones under build/asio-sources/.
rm -rf build || exit 1
find . -name CMakeCache.txt -delete
find . -name CMakeFiles -type d -exec rm -rf "{}" \; 2> /dev/null
rm -f Makefile
rm -f *.cmake
rm -rf _CPack_Packages 2> /dev/null
rm CPack* 2> /dev/null
rm install_manifest.txt 2> /dev/null
