#!/bin/bash
# sign the terminal distribution and combined AppKit bundle before packaging each download.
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

cd "$(dirname "$0")/../.."
suffix="${version}_macos_$(uname -m)"
output="dist/$version"
dir="$output/musikcube_$suffix"
staged="$output/musikcube.app"
[[ -d "$dir" ]] || { echo "missing staged distribution: $dir" >&2; exit 1; }
[[ -d "$staged" ]] || { echo "missing staged bundle: $staged" >&2; exit 1; }

# keep submissions private to this run until Apple accepts both.
mkdir -p build
temp=$(mktemp -d "build/notarize.XXXXXX")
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
  sign "$runtime/musikcube"
  sign "$runtime/musikcubed"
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

# keep the production identity out of local builds, even if signing fails.
app="$temp/musikcube.app"
ditto "$staged" "$app"
plist="$app/Contents/Info.plist"
plutil -replace CFBundleIdentifier -string com.musikcube.launcher "$plist"
plutil -replace CFBundleName -string musikcube "$plist"
plutil -replace CFBundleDisplayName -string musikcube "$plist"

# sign both players before the outer signature seals the launcher and its resources.
sign_runtime "$app/Contents/Resources/musikcore"
sign "$app/Contents/MacOS/musikcube"
sign "$app"
codesign --verify --deep --strict "$app"

terminal_zip="$temp/musikcube_$suffix.zip"
appkit_dmg="$temp/musikcube-appkit_$suffix.dmg"
ditto -c -k --keepParent "$dir" "$terminal_zip"
node script/macos/create-appkit-dmg.js "$app" "$appkit_dmg"
codesign --timestamp --identifier com.musikcube.launcher.dmg --sign "$identity" "$appkit_dmg"
codesign --verify --strict -R "=$developer_id_requirement" "$appkit_dmg"

submit "$terminal_zip"
submit "$appkit_dmg"

# staple the ticket to the distributed image so Gatekeeper can verify it offline.
xcrun stapler staple "$appkit_dmg"
xcrun stapler validate "$appkit_dmg"
mv "$terminal_zip" "$appkit_dmg" "$output/"
