#!/usr/bin/env bash
# Create and push the next release tag. CI (release.yml) builds and publishes it,
# and the board picks it up on its next check.
# Usage: scripts/release.sh [patch|minor|major]   (default: patch)
set -euo pipefail

bump=${1:-patch}

git fetch origin --tags --quiet
[ "$(git rev-parse --abbrev-ref HEAD)" = main ] || { echo "Not on main"; exit 1; }
[ -z "$(git status --porcelain)" ] || { echo "Working tree not clean"; exit 1; }
[ "$(git rev-parse HEAD)" = "$(git rev-parse origin/main)" ] || { echo "main differs from origin/main (pull/push first)"; exit 1; }

last=$(git tag --list 'v[0-9]*' --sort=-v:refname | head -n1)
if [ -z "$last" ]; then
  new=v0.1.0
else
  IFS=. read -r MA MI PA <<<"${last#v}"
  case "$bump" in
    major) MA=$((MA + 1)); MI=0; PA=0 ;;
    minor) MI=$((MI + 1)); PA=0 ;;
    patch) PA=$((PA + 1)) ;;
    *) echo "usage: $0 [patch|minor|major]"; exit 1 ;;
  esac
  new="v$MA.$MI.$PA"
fi

read -r -p "Tag $new on $(git rev-parse --short HEAD) (previous: ${last:-none})? [y/N] " ans
[ "$ans" = y ] || { echo "Aborted"; exit 1; }
git tag -a "$new" -m "$new"
git push origin "$new"
echo "Pushed $new. Watch the 'release' workflow in GitHub Actions."
