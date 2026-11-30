#!/bin/bash
# sign the staged standalone distribution and package the accepted binaries.
set -eo pipefail

if [[ $# -lt 3 || $# -gt 4 ]]; then
  echo "usage: $0 <version> <Developer ID identity> <notarytool profile> [keychain]" >&2
  exit 2
fi
version=$1
identity=$2
profile=$3

# CI stores its notary profile in the temporary keychain it added to the search list.
keychain_args=()
if [[ $# -eq 4 ]]; then
  keychain_args=(--keychain "$4")
fi

cd "$(dirname "$0")/.."
name="musikcube_${version}_macos_$(uname -m)"
dir="dist/$version/$name"
[[ -d "$dir" ]] || { echo "missing staged distribution: $dir" >&2; exit 1; }

# keep the submission private to this run until apple accepts it.
temp=$(mktemp -d "dist/$version/.notarize.XXXXXX")
trap 'rm -rf "$temp"' EXIT

# sign every executable and library that ships in the archive.
shopt -s nullglob
binaries=(
  "$dir/musikcube" "$dir/musikcubed" "$dir/libmusikcore.dylib"
  "$dir"/lib/*.dylib "$dir"/plugins/*.dylib
)
if [[ -f "$dir/plugins/musikcube-projectm" ]]; then
  binaries+=("$dir/plugins/musikcube-projectm")
fi

# this certificate extension identifies a Developer ID Application signing identity.
# verify each signature before spending time on the submission.
developer_id_requirement='anchor apple generic and certificate leaf[field.1.2.840.113635.100.6.1.13] exists'
for file in "${binaries[@]}"; do
  echo "Signing $file"
  codesign --force --timestamp --options runtime --sign "$identity" "$file"
  echo "Verifying $file"
  # the leading equals tells codesign the requirement is inline text.
  codesign --verify --strict -R "=$developer_id_requirement" "$file"
done

# submit the same zip that users will download, including its top-level directory.
ditto -c -k --keepParent "$dir" "$temp/$name.zip"
credentials=(--keychain-profile "$profile" "${keychain_args[@]}")
submission="$temp/submission.json"
if ! xcrun notarytool submit "$temp/$name.zip" "${credentials[@]}" \
    --wait --timeout 45m --output-format json > "$submission" ||
    [[ $(plutil -extract status raw "$submission") != Accepted ]]; then
  # when apple assigns a submission id, its log identifies the files that failed.
  cat "$submission" >&2
  if id=$(plutil -extract id raw "$submission" 2>/dev/null); then
    xcrun notarytool log "$id" "${credentials[@]}" >&2
  fi
  exit 1
fi

mv "$temp/$name.zip" "dist/$version/"
