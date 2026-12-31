#!/bin/sh
set -e
cd "$(dirname "$0")/../.."
if [ -f Makefile ]; then
    make clean
fi
# removing build also clears the staged sources under build/third-party/.
rm -rf bin build _CPack_Packages
find . -type d -name CMakeFiles -prune -exec rm -rf {} +
find . -type f -name CMakeCache.txt -delete
rm -f Makefile cmake_install.cmake CTestTestfile.cmake CPackConfig.cmake CPackSourceConfig.cmake install_manifest.txt
