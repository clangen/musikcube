#!/bin/sh
set -eu
cd "${1:-bin/release}"

# the Linux runtime resolves its own libraries relative to each binary.
for file in ./lib/* ./plugins/*.so ./*.so; do
    if [ -f "$file" ]; then
        chmod -x "$file"
    fi
done

for file in ./lib/*; do
    [ -f "$file" ] || continue
    patchelf --set-rpath '$ORIGIN' "$file"
done

# plugins also need the core library in the parent directory.
for file in ./plugins/*.so; do
    patchelf --set-rpath '$ORIGIN:$ORIGIN/..:$ORIGIN/../lib' "$file"
done

for file in ./musikcube ./musikcubed ./libmusikcore.so; do
    patchelf --set-rpath '$ORIGIN:$ORIGIN/lib' "$file"
done
