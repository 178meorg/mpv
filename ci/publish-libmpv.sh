#!/usr/bin/env bash
set -euo pipefail

version=${RELEASE_TAG#libmpv-}
archives=()
if [[ $PLATFORM == all || $PLATFORM == windows ]]; then
    archives+=("libmpv-$version-windows-x86_64.7z")
    if [[ -z $LLVM_RELEASE ]]; then
        mv ../llvm/llvm-linux-x86_64.tar.zst "$LLVM_ARCHIVE"
        archives+=("$LLVM_ARCHIVE")
    fi
    if [[ -z $SDK_RELEASE ]]; then archives+=("$SDK_ARCHIVE"); fi
fi
if [[ $PLATFORM == all || $PLATFORM == macos ]]; then
    archives+=("libmpv-$version-macos-arm64.tar.gz" "libmpv-$version-macos-x86_64.tar.gz")
fi
for archive in "${archives[@]}"; do test -s "$archive"; done

metadata="$RUNNER_TEMP/release.json"
notes="$RUNNER_TEMP/notes.md"
if gh release view "$RELEASE_TAG" --json body,assets,isDraft > "$metadata"; then
    jq -j '.body // ""' "$metadata" > "$notes"
else
    printf 'mpv commit `%s`\n' "$(git rev-parse HEAD)" > "$notes"
    gh release create "$RELEASE_TAG" --verify-tag --draft --title "$RELEASE_TAG" --notes-file "$notes"
    gh release view "$RELEASE_TAG" --json body,assets,isDraft > "$metadata"
fi

if [[ $PLATFORM == all || $PLATFORM == linux ]]; then
    ref=$(cat linux-image.txt)
    digest=${ref#"$IMAGE@"}
    [[ $ref == "$IMAGE@$digest" && $digest =~ ^sha256:[0-9a-f]{64}$ ]]
    # Update just the generated Linux block, including notes from older releases.
    python3 - "$notes" "$ref" "$IMAGE:$RELEASE_TAG" <<'PYTHON'
from pathlib import Path
import re
import sys

path, image, tag = sys.argv[1:]
notes = Path(path).read_text()
block = f'Linux x86_64 AppImage toolchain\n\n```sh\ndocker pull {image}\n```\n\nImage tag `{tag}`'
pattern = r'^Linux x86_64 AppImage toolchain\n\n```sh\ndocker pull [^\n]+\n```\n\nImage tag `[^`\n]+`'
notes, count = re.subn(pattern, block, notes, count=1, flags=re.MULTILINE)
if not count:
    notes = notes.rstrip() + '\n\n' + block + '\n'
Path(path).write_text(notes)
PYTHON
fi

if (( ${#archives[@]} )); then
    previous="$RUNNER_TEMP/previous-sums.txt"
    : > "$previous"
    if jq -e 'any(.assets[]; .name == "SHA256SUMS.txt")' "$metadata" >/dev/null; then
        gh release download "$RELEASE_TAG" --pattern SHA256SUMS.txt --output "$previous" --clobber
    fi
    sha256sum "${archives[@]}" > SHA256SUMS.txt
    awk 'NR == FNR { updated[$2] = 1; next } !($2 in updated)' SHA256SUMS.txt "$previous" > "$RUNNER_TEMP/retained-sums.txt"
    cat "$RUNNER_TEMP/retained-sums.txt" >> SHA256SUMS.txt
    gh release upload "$RELEASE_TAG" "${archives[@]}" --clobber
    gh release upload "$RELEASE_TAG" SHA256SUMS.txt --clobber
fi

if jq -e '.isDraft' "$metadata" >/dev/null; then
    gh release edit "$RELEASE_TAG" --notes-file "$notes" --draft=false
elif [[ $PLATFORM == all || $PLATFORM == linux ]]; then
    gh release edit "$RELEASE_TAG" --notes-file "$notes"
fi
