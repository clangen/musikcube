#!/bin/bash
# sign the standalone terminal distribution and Carbon app before packaging each download.
set -eo pipefail

if [[ $# -lt 3 || $# -gt 4 ]]; then
  echo "usage: $0 <version> <Developer ID identity> <notarytool profile> [keychain]" >&2
  exit 2
fi
version=$1
identity=$2
profile=$3

# CI stores its notary profile in the temporary keychain it added to the search list.
credentials=(--keychain-profile "$profile")
if [[ $# -eq 4 ]]; then
  credentials+=(--keychain "$4")
fi

cd "$(dirname "$0")/.."
suffix="${version}_macos_$(uname -m)"
output="dist/$version"
dir="$output/musikcube_$suffix"
app="$output/musikcube-carbon.app"
[[ -d "$dir" ]] || { echo "missing staged distribution: $dir" >&2; exit 1; }
[[ -d "$app" ]] || { echo "missing staged bundle: $app" >&2; exit 1; }

# keep submissions private to this run until Apple accepts both.
temp=$(mktemp -d "$output/.notarize.XXXXXX")
trap 'rm -rf "$temp"' EXIT

# this certificate extension identifies a Developer ID Application signing identity.
developer_id_requirement='anchor apple generic and certificate leaf[field.1.2.840.113635.100.6.1.13] exists'
sign() {
  local file=$1
  echo "Signing $file"
  codesign --force --timestamp --options runtime --sign "$identity" "$file"
  # the leading equals tells codesign the requirement is inline text.
  codesign --verify --strict -R "=$developer_id_requirement" "$file"
}

shopt -s nullglob
sign_runtime() {
  local runtime=$1 file
  for file in "$runtime/libmusikcore.dylib" "$runtime"/lib/*.dylib "$runtime"/plugins/*.dylib; do
    sign "$file"
  done
  if [[ -f "$runtime/plugins/musikcube-projectm" ]]; then
    sign "$runtime/plugins/musikcube-projectm"
  fi
}

submit() {
  local archive=$1 submission="$temp/submission.json" id
  if ! xcrun notarytool submit "$archive" "${credentials[@]}" \
      --wait --timeout 45m --output-format json > "$submission" ||
      [[ $(plutil -extract status raw "$submission") != Accepted ]]; then
    # when Apple assigns a submission id, its log identifies the files that failed.
    cat "$submission" >&2
    if id=$(plutil -extract id raw "$submission" 2>/dev/null); then
      xcrun notarytool log "$id" "${credentials[@]}" >&2
    fi
    exit 1
  fi
}

sign_runtime "$dir"
sign "$dir/musikcube"
sign "$dir/musikcubed"

# the outer signature seals every file under Resources, including the plugins.
sign_runtime "$app/Contents/Resources/musikcore"
sign "$app"
codesign --verify --deep --strict "$app"

terminal_zip="$temp/musikcube_$suffix.zip"
carbon_zip="$temp/musikcube-carbon_$suffix.zip"
ditto -c -k --keepParent "$dir" "$terminal_zip"
ditto -c -k --keepParent "$app" "$carbon_zip"
submit "$terminal_zip"
submit "$carbon_zip"

# staple the ticket to the bundle so Gatekeeper can verify it offline.
xcrun stapler staple "$app"
xcrun stapler validate "$app"
rm "$carbon_zip"
ditto -c -k --keepParent "$app" "$carbon_zip"
mv "$terminal_zip" "$carbon_zip" "$output/"
