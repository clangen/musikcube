#!/bin/sh
set -eu

# the Linux runtime resolves its own libraries relative to each binary.
for file in ./bin/lib/* ./bin/plugins/*.so ./bin/*.so; do
    if [ -f "$file" ]; then
        chmod -x "$file"
    fi
done

for file in ./bin/lib/*; do
    [ -f "$file" ] || continue
    patchelf --set-rpath '$ORIGIN' "$file"
done

# plugins also need the core library in the parent directory.
for file in ./bin/plugins/*.so; do
    patchelf --set-rpath '$ORIGIN:$ORIGIN/..:$ORIGIN/../lib' "$file"
done

for file in bin/musikcube bin/musikcubed bin/libmusikcore.so; do
    patchelf --set-rpath '$ORIGIN:$ORIGIN/lib' "$file"
done
