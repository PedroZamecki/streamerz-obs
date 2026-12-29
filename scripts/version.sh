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
next=
if printf '%s\n' "$subjects" | grep -qE '^[a-z]+(\([^)]*\))?!:'; then
  next="$((major + 1)).0.0"
elif printf '%s\n' "$subjects" | grep -qE '^feat(\([^)]*\))?:'; then
  next="$major.$((minor + 1)).0"
elif printf '%s\n' "$subjects" | grep -qE '^(fix|perf)(\([^)]*\))?:'; then
  next="$major.$minor.$((patch + 1))"
fi
# A version chosen by hand wins over the commit types, until that version has been released.
if [ -n "$next" ] && [ -f scripts/next-version ]; then
  pinned=$(cat scripts/next-version)
  if [ "$pinned" != "${last#v}" ] &&
     [ "$(printf '%s\n' "${last#v}" "$pinned" | sort -V | tail -n1)" = "$pinned" ]; then
    next=$pinned
  fi
fi
[ -z "$next" ] || echo "$next"
