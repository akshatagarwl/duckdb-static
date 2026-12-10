#!/usr/bin/env bash
# Sign the closures of flake outputs into a directory laid out as assets of
# the `nix-cache` release: one flat directory, each NAR next to its .narinfo.
#
# The signature covers the store path, NAR hash and references, not the URL,
# so rewriting the URL to the flat layout keeps it valid.
#
# Usage: NIX_SIGNING_KEY=... scripts/export-nars.sh <dir> <installable>...
set -euo pipefail

cache=$1
shift
key="$(mktemp)"
trap 'rm -f "$key"' EXIT
printf '%s' "$NIX_SIGNING_KEY" > "$key"
nix copy --to "file://$cache?compression=zstd&compression-level=19&secret-key=$key" "$@"
cd "$cache"
mv nar/* .
rmdir nar
for f in *.narinfo; do sed 's|^URL: nar/|URL: |' "$f" > "$f.tmp" && mv "$f.tmp" "$f"; done
rm -f nix-cache-info
ls -la
