#!/usr/bin/env bash
set -euo pipefail

stem="CBA03Studio-gsusb-v${TAG#gsusb-v}"
exe="$stem-windows-x64.exe"
portable="$stem-windows-x64-portable.zip"
source="$stem-third-party-source.zip"
sums=SHA256SUMS.txt

cd out
sha256sum "$exe" "$portable" "$source" > "$sums"
latest=$(gh api "repos/$REPO/releases/latest" --jq .tag_name)
notes=$(mktemp)
cat > "$notes" <<'EOF'
这是达妙单通道 USB2CANFD 的 gs_usb 实验版，已知验证范围为 Classic CAN 1 Mbit/s。
原厂固件和 CAN FD 5M 使用 main 的达妙 DLL 版。两个版本独立安装。

Windows x64 提供安装包和免安装 ZIP。SHA256SUMS.txt 可用于核对下载文件，第三方源码与发行 DLL 对应。

## Code signing policy
EOF
if [[ "$SIGNPATH_ENABLED" == true ]]; then
  echo '本版由 SignPath Foundation 提供代码签名。' >> "$notes"
else
  echo '这是尚未签名的首个 gs_usb 预览版。' >> "$notes"
fi
echo "详见 [代码签名政策](https://github.com/$REPO/blob/$TAG/CODE_SIGNING.md)。" >> "$notes"

if gh release view "$TAG" --repo "$REPO" >/dev/null 2>&1; then
  test "$(gh release view "$TAG" --repo "$REPO" --json isDraft --jq .isDraft)" = true
  gh release upload "$TAG" "$exe" "$portable" "$source" "$sums" --repo "$REPO" --clobber
  gh release edit "$TAG" --repo "$REPO" --notes-file "$notes"
else
  gh release create "$TAG" "$exe" "$portable" "$source" "$sums" --repo "$REPO" \
    --verify-tag --draft --prerelease --latest=false --title "CBA03 Studio gs_usb ${TAG#gsusb-}" --notes-file "$notes"
fi
rm -f "$notes"

verified=$(mktemp -d)
gh release download "$TAG" --repo "$REPO" --dir "$verified"
cmp "$sums" "$verified/$sums"
(cd "$verified" && sha256sum --check "$sums")
test "$(stat -c %s "$verified/$exe")" = "$(stat -c %s "$exe")"
test "$(gh api "repos/$REPO/releases/latest" --jq .tag_name)" = "$latest"
printf 'Verified draft %s. Promote as a prerelease only after hardware acceptance.\n' "$TAG"
