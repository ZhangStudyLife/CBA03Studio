#!/usr/bin/env bash
set -euo pipefail

version=$(tr -d '\r\n' < VERSION)
[[ "$TAG" == "v$version" ]]
# An older tag may finish building after a newer release. Never roll back the OTA channel.
published=$(gh release list --repo "$REPO" --exclude-drafts --exclude-pre-releases --limit 100 \
    --json tagName --jq '.[] | .tagName | select(test("^v[0-9]+[.][0-9]+[.][0-9]+$"))' | sort -V | tail -n1)
if [[ -n "$published" ]] && printf '%s\n%s\n' "$TAG" "$published" | sort -V -C; then
    echo "Refusing to replace $published with $TAG" >&2
    exit 1
fi
cd out
exe="CBA03Studio-$TAG-windows-x64.exe"
source="CBA03Studio-$TAG-third-party-source.zip"
manifest=CBA03Studio-update.json
sums=SHA256SUMS.txt
digest=$(sha256sum "$exe" | cut -d' ' -f1)
size=$(stat -c %s "$exe")
jq -n --arg tag "$TAG" --arg name "$exe" --arg digest "sha256:$digest" \
    --arg url "https://github.com/$REPO/releases/download/$TAG/$exe" --argjson size "$size" \
    '{tag_name:$tag,draft:false,prerelease:false,assets:[{name:$name,state:"uploaded",size:$size,digest:$digest,browser_download_url:$url}]}' > "$manifest"
sha256sum "$exe" "$source" "$manifest" > "$sums"
notes=$(mktemp)
trap 'rm -f "$notes"' EXIT
awk -v version="$version" '/^## / {if (found) exit; found=($2 == version); next} found {print}' ../CHANGELOG.md > "$notes"
grep -q '[^[:space:]]' "$notes"
printf '\nWindows x64 原厂版，内含达妙 DM_DeviceSDK 运行库。此安装包未进行代码签名。已安装的原厂版可通过“检查并更新”原地升级。\n' >> "$notes"

if gh release view "$TAG" --repo "$REPO" >/dev/null 2>&1; then
    [[ "$(gh release view "$TAG" --repo "$REPO" --json isDraft --jq .isDraft)" == true ]]
else
    gh release create "$TAG" --repo "$REPO" --verify-tag --draft --title "CBA03 Studio $version" --notes-file "$notes"
fi
gh release upload "$TAG" "$exe" "$source" "$manifest" "$sums" --repo "$REPO" --clobber
assets=$(gh release view "$TAG" --repo "$REPO" --json assets)
for file in "$exe" "$source" "$manifest" "$sums"; do
    hash=$(sha256sum "$file" | cut -d' ' -f1)
    bytes=$(stat -c %s "$file")
    jq -e --arg name "$file" --arg hash "sha256:$hash" --argjson size "$bytes" \
        'any(.assets[]; .name == $name and .state == "uploaded" and .digest == $hash and .size == $size)' <<< "$assets" >/dev/null
done
gh release edit "$TAG" --repo "$REPO" --draft=false --prerelease=false --latest --notes-file "$notes"
[[ "$(gh api "repos/$REPO/releases/latest" --jq .tag_name)" == "$TAG" ]]
