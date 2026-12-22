#!/bin/sh
# Prints the version to release, from the conventional commits since the last tag: `type!:` is major,
# feat is minor, fix and perf are patch. Prints nothing when there is nothing to release.
set -eu
last=$(git tag --list 'v[0-9]*' --sort=-v:refname | head -n1)
[ -n "$last" ] || { echo 1.0.0; exit 0; }
subjects=$(git log --no-merges --format=%s "$last..HEAD")
IFS=. read -r major minor patch <<V
${last#v}
V
if printf '%s\n' "$subjects" | grep -qE '^[a-z]+(\([^)]*\))?!:'; then
  echo "$((major + 1)).0.0"
elif printf '%s\n' "$subjects" | grep -qE '^feat(\([^)]*\))?:'; then
  echo "$major.$((minor + 1)).0"
elif printf '%s\n' "$subjects" | grep -qE '^(fix|perf)(\([^)]*\))?:'; then
  echo "$major.$minor.$((patch + 1))"
fi
