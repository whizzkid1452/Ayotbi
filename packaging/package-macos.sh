#!/usr/bin/env bash
set -euo pipefail

if [[ "$(uname -s)" != Darwin || $# -lt 2 || $# -gt 3 ]]; then
    printf '사용법: %s <빌드 폴더> <새 출력 폴더> [--sign|--notarize]\n' "$0" >&2
    exit 2
fi

build="$(cd "$1" && pwd)"
mkdir -p "$(dirname "$2")"
output_parent="$(cd "$(dirname "$2")" && pwd)"
output="$output_parent/$(basename "$2")"
mode="${3:-local}"
root="$(cd "$(dirname "$0")/.." && pwd)"
entitlements="$root/packaging/macos/plugin-host.entitlements"

case "$mode" in
    local) identity=- ;;
    --sign|--notarize)
        : "${AYOTBI_MAC_SIGN_IDENTITY:?Developer ID Application 인증서 이름이 필요합니다.}"
        identity="$AYOTBI_MAC_SIGN_IDENTITY"
        if [[ "$identity" == - ]] || ! grep -Eq '^CMAKE_BUILD_TYPE:[^=]+=Release$' "$build/CMakeCache.txt" ||
           ! grep -Eq '^BUILD_TESTING:[^=]+=OFF$' "$build/CMakeCache.txt"; then
            printf '배포 서명에는 테스트가 꺼진 Release 빌드와 Developer ID가 필요합니다.\n' >&2
            exit 1
        fi
        ;;
    *) printf '지원하지 않는 패키지 옵션입니다.\n' >&2; exit 2 ;;
esac

if [[ "$mode" == --notarize ]]; then
    : "${AYOTBI_NOTARY_PROFILE:?notarytool 키체인 프로필 이름이 필요합니다.}"
    xcrun --find notarytool >/dev/null
    xcrun --find stapler >/dev/null
fi

mkdir -m 700 "$output"
stage="$output/install"
cmake --install "$build" --prefix "$stage" --component Desktop
app="$stage/Ayotbi.app"
helpers="$app/Contents/Helpers"
sine="$app/Contents/PlugIns/Ayotbi Sine.vst3"
plugin_probe="$helpers/Ayotbi Plugin Probe.app"
audio_probe="$helpers/Ayotbi Audio Probe.app"
renderer="$helpers/Ayotbi Render Worker.app"
sparkle="$app/Contents/Frameworks/Sparkle.framework"
soundtouch="$app/Contents/Frameworks/libSoundTouch.dylib"

version="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$app/Contents/Info.plist")"
architecture="$(lipo -archs "$app/Contents/MacOS/Ayotbi" | tr ' ' '-')"
plutil -lint "$entitlements"
for path in "$app" "$sine" "$plugin_probe" "$audio_probe" "$renderer"; do
    test -d "$path"
done
for tool in ayotbi-project ayotbi-version ayotbi-build-info ayotbi-control; do
    test -x "$helpers/$tool"
done
test -f "$soundtouch"

assistant_source="$root/tools/ai-edit"
assistant_build="$output/assistant-build"
assistant="$app/Contents/Resources/ai-edit"
node_version=22.23.5
node_distribution="node-v$node_version-darwin-$architecture"
case "$architecture" in
    arm64) node_sha256=d0c68c321161bb2c6483efea9a343010dea8e5e7f60d73c6a7eba140016d662f ;;
    x86_64)
        node_distribution="node-v$node_version-darwin-x64"
        node_sha256=d68bf234a07781141dfca61ae4461c24560f70bd53223d76a41529eb02e8554e ;;
    *) printf '지원하지 않는 Node.js 아키텍처입니다. %s\n' "$architecture" >&2; exit 1 ;;
esac
node_archive="$assistant_build/$node_distribution.tar.xz"
mkdir -p "$assistant_build" "$assistant/dist"
if [[ -n "${AYOTBI_NODE_ARCHIVE:-}" ]]; then
    cp "$AYOTBI_NODE_ARCHIVE" "$node_archive"
else
    curl --fail --silent --show-error --location --proto '=https' --retry 2 --max-time 120 \
        "https://nodejs.org/dist/v$node_version/$node_distribution.tar.xz" -o "$node_archive"
fi
printf '%s  %s\n' "$node_sha256" "$node_archive" | shasum -a 256 -c
tar -xJf "$node_archive" -C "$assistant_build" "$node_distribution/bin/node" "$node_distribution/LICENSE"
install -m 755 "$assistant_build/$node_distribution/bin/node" "$helpers/ayotbi-node"
lipo "$helpers/ayotbi-node" -verify_arch "$architecture"
install -m 644 "$assistant_build/$node_distribution/LICENSE" "$assistant/Node.js-LICENSE.txt"
node -e 'require("node:sqlite").DatabaseSync' || {
    printf 'AI 편집을 패키징하려면 Node.js 22.13 이상이 필요합니다.\n' >&2
    exit 1
}
cp "$assistant_source"/{package.json,package-lock.json,tsconfig.json} "$assistant_build/"
cp -R "$assistant_source/src" "$assistant_build/src"
(
    cd "$assistant_build"
    npm ci --ignore-scripts --no-audit --no-fund
    npm run build
    npm ci --omit=dev --ignore-scripts --no-audit --no-fund
)
cp "$assistant_build/package.json" "$assistant/"
for entry in "$assistant_build"/dist/*.js; do
    case "${entry##*/}" in *.test.js|cli.js) continue ;; esac
    cp "$entry" "$assistant/dist/"
done
mv "$assistant_build/node_modules" "$assistant/node_modules"

sign() {
    local target="$1"
    local plugin_host="$2"
    shift 2
    if [[ "$mode" == local ]]; then
        codesign --force --sign - "$@" "$target"
    elif [[ "$plugin_host" == yes ]]; then
        codesign --force --sign "$identity" --timestamp --options runtime --entitlements "$entitlements" "$@" "$target"
    else
        codesign --force --sign "$identity" --timestamp --options runtime "$@" "$target"
    fi
}

sign "$sine" no
sign "$soundtouch" no
sign "$audio_probe" no
sign "$plugin_probe" yes
sign "$renderer" yes
for tool in ayotbi-project ayotbi-version ayotbi-build-info ayotbi-control; do
    sign "$helpers/$tool" no
done
if /usr/libexec/PlistBuddy -c 'Print :SUFeedURL' "$app/Contents/Info.plist" >/dev/null 2>&1; then
    test -d "$sparkle"
    if [[ "$mode" != local ]]; then
        sparkle_version="$sparkle/Versions/Current"
        sign "$sparkle_version/XPCServices/Installer.xpc" no
        sign "$sparkle_version/XPCServices/Downloader.xpc" no --preserve-metadata=entitlements
        sign "$sparkle_version/Autoupdate" no
        sign "$sparkle_version/Updater.app" no
        sign "$sparkle" no
    fi
fi
sign "$helpers/ayotbi-node" no --entitlements "$root/packaging/macos/node.entitlements"
sign "$app" yes
codesign --verify --deep --strict "$app"
(cd "$assistant" && "$helpers/ayotbi-node" --input-type=module -e 'await import("@langchain/openai"); await import("@langchain/anthropic"); await import("@langchain/langgraph"); await import("node:sqlite")')

"$helpers/ayotbi-build-info" > "$output/build-info.json"
"$helpers/ayotbi-version" tools > "$output/git-tools.json"
"$plugin_probe/Contents/MacOS/Ayotbi Plugin Probe" --scan --format VST3 --candidate "$sine" > "$output/sine-scan.json"
python3 - "$output" <<'PY'
import json
import sys
from pathlib import Path

folder = Path(sys.argv[1])
tools = json.loads((folder / "git-tools.json").read_text())
scan = json.loads((folder / "sine-scan.json").read_text())
sine_found = any(
    result.get("status") == "passed" and any(
        plugin.get("name") == "Ayotbi Sine" and plugin.get("status") == "passed"
        for plugin in result.get("plugins", [])
    )
    for result in scan.get("results", [])
)
if not tools.get("found") or scan.get("failedCandidates") or not sine_found:
    raise SystemExit("설치 후보에서 Git·LFS 또는 Sine 검색에 실패했습니다.")
PY

ln -s /Applications "$stage/Applications"
image="$output/Ayotbi-$version-macos-$architecture.dmg"
hdiutil create -volname Ayotbi -srcfolder "$stage" -format UDZO "$image"
hdiutil verify "$image"
if [[ "$mode" != local ]]; then
    codesign --force --sign "$identity" --timestamp "$image"
    codesign --verify --strict "$image"
fi
if [[ "$mode" == --notarize ]]; then
    xcrun notarytool submit "$image" --keychain-profile "$AYOTBI_NOTARY_PROFILE" --wait
    xcrun stapler staple "$image"
    xcrun stapler validate "$image"
    spctl --assess --type open --context context:primary-signature "$image"
fi

(cd "$output" && LC_ALL=C shasum -a 256 "$(basename "$image")" > SHA256SUMS.txt)
printf '패키지 확인 완료. %s\n' "$image"
