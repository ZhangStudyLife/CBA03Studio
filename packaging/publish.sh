#!/usr/bin/env bash
set -euo pipefail

stem="CBA03Studio-gsusb-$TAG"
exe="$stem-windows-x64.exe"
portable="$stem-windows-x64-portable.zip"
source="$stem-third-party-source.zip"
manifest=CBA03Studio-gsusb-update.json
sums=SHA256SUMS.txt

cd out
sha=$(sha256sum "$exe" | cut -d ' ' -f1)
size=$(stat -c %s "$exe")
jq -n --arg tag "$TAG" --arg name "$exe" --arg sha "sha256:$sha" --argjson size "$size" \
  --arg url "https://github.com/$REPO/releases/download/$TAG/$exe" \
  '{tag_name:$tag,draft:false,prerelease:false,assets:[{name:$name,state:"uploaded",size:$size,digest:$sha,browser_download_url:$url}]}' > "$manifest"
sha256sum "$exe" "$portable" "$source" "$manifest" > "$sums"

notes=$(mktemp)
cat > "$notes" <<'EOF'
适用于刷入 gs_usb 固件的达妙单通道 USB2CANFD。原厂固件用户可继续使用原厂构建，切换固件后请手动安装 gs_usb 版。

Windows x64 提供安装包和免安装 ZIP。请用 SHA256SUMS.txt 核对文件，第三方源码与安装包对应。

## Code signing policy
EOF
if [[ "$SIGNPATH_ENABLED" == true ]]; then
  echo '本版由 SignPath Foundation 提供代码签名。' >> "$notes"
else
  echo '这是尚未签名的首个 gs_usb 版本。' >> "$notes"
fi
echo "详见 [代码签名政策](https://github.com/$REPO/blob/$TAG/CODE_SIGNING.md)。" >> "$notes"

if gh release view "$TAG" --repo "$REPO" >/dev/null 2>&1; then
  test "$(gh release view "$TAG" --repo "$REPO" --json isDraft --jq .isDraft)" = true
  gh release upload "$TAG" "$exe" "$portable" "$source" "$manifest" "$sums" --repo "$REPO" --clobber
else
  gh release create "$TAG" "$exe" "$portable" "$source" "$manifest" "$sums" \
    --repo "$REPO" --verify-tag --draft --title "CBA03 Studio gs_usb $TAG" --notes-file "$notes"
fi
rm -f "$notes"

verified=$(mktemp -d)
gh release download "$TAG" --repo "$REPO" --dir "$verified"
cmp "$sums" "$verified/$sums"
(cd "$verified" && sha256sum --check "$sums")
test "$(stat -c %s "$verified/$exe")" = "$size"

gh release edit "$TAG" --repo "$REPO" --draft=false --latest
origin="https://github.com/$REPO/releases/latest/download"
curl -fsSL --retry 4 --retry-all-errors "$origin/$manifest" -o "$verified/public-update.json"
cmp "$manifest" "$verified/public-update.json"
curl -fsSL --retry 4 --retry-all-errors "$(jq -r '.assets[0].browser_download_url' "$manifest")" -o "$verified/public.exe"
test "$(sha256sum "$verified/public.exe" | cut -d ' ' -f1)" = "$sha"
test "$(stat -c %s "$verified/public.exe")" = "$size"
legacy_status=$(curl -sSL --retry 2 -o /dev/null -w '%{http_code}' "$origin/CBA03Studio-update.json")
test "$legacy_status" = 404
