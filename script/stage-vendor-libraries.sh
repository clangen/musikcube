#!/bin/bash

set -e

VENDOR_DIR=${1:-vendor}
RUNTIME_DIR=${2:-bin/release}

rm -rf "$RUNTIME_DIR"/lib/
rm -f "$RUNTIME_DIR"/plugins/lib
mkdir -p "$RUNTIME_DIR"/lib/

echo "[stage-vendor-libraries] staging Linux .so files..."

cp "$VENDOR_DIR"/bin/lib/libavcodec-musikcube.so.63 "$RUNTIME_DIR"/lib
cp "$VENDOR_DIR"/bin/lib/libavformat-musikcube.so.63 "$RUNTIME_DIR"/lib
cp "$VENDOR_DIR"/bin/lib/libavutil-musikcube.so.61 "$RUNTIME_DIR"/lib
cp "$VENDOR_DIR"/bin/lib/libswresample-musikcube.so.7 "$RUNTIME_DIR"/lib
cp "$VENDOR_DIR"/bin/lib/lib{crypto,ssl}.so.4 "$RUNTIME_DIR"/lib
cp "$VENDOR_DIR"/bin/lib/libcurl.so.4 "$RUNTIME_DIR"/lib
cp "$VENDOR_DIR"/bin/lib/libmp3lame.so.0 "$RUNTIME_DIR"/lib
cp "$VENDOR_DIR"/bin/lib/libmicrohttpd.so.12 "$RUNTIME_DIR"/lib
cp "$VENDOR_DIR"/bin/lib/libopenmpt.so.5 "$RUNTIME_DIR"/lib
cp "$VENDOR_DIR"/bin/lib/libgme.so.0 "$RUNTIME_DIR"/lib
cp "$VENDOR_DIR"/bin/lib/libtag.so.2 "$RUNTIME_DIR"/lib

# Search the configured target paths before using platform defaults.
if [[ -n $MUSIKCUBE_RUNTIME_LIB_DIRS ]]; then
    IFS=: read -r -a system_dirs <<< "$MUSIKCUBE_RUNTIME_LIB_DIRS"
else
    multiarch=$("${CC:-cc}" -print-multiarch 2>/dev/null || true)
    system_dirs=()
    if [[ -n $multiarch ]]; then
        system_dirs+=("/usr/lib/$multiarch" "/lib/$multiarch")
    fi
    system_dirs+=(/usr/lib64 /lib64 /usr/lib /lib)
fi

stage_system_library() {
    local name=$1 dir
    for dir in "${system_dirs[@]}"; do
        if [[ -f "$dir/$name" ]]; then
            cp "$dir/$name" "$RUNTIME_DIR"/lib/
            return
        fi
    done
    if [[ $2 == required ]]; then
        printf 'Missing required runtime library %s (searched %s)\n' "$name" "${system_dirs[*]}" >&2
        return 1
    fi
}

# Stage the target runtime libraries selected by the build profile.
read -r -a required_libraries <<< "${MUSIKCUBE_REQUIRED_RUNTIME_LIBS-}"
read -r -a optional_libraries <<< "${MUSIKCUBE_OPTIONAL_RUNTIME_LIBS-}"
for name in "${required_libraries[@]}"; do
    stage_system_library "$name" required
done
for name in "${optional_libraries[@]}"; do
    stage_system_library "$name" optional
done

cmake -E remove_directory "$RUNTIME_DIR"/share/terminfo
mkdir -p "$RUNTIME_DIR"/share/terminfo
cp -Rp "$VENDOR_DIR/sysroot/usr/share/terminfo/." "$RUNTIME_DIR"/share/terminfo/
