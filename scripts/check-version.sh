#!/bin/sh
set -eu

version=$(sed -n 's/^#define WIISPIN_VERSION "\([^"]*\)"$/\1/p' src/version.h)
if [ -z "$version" ]; then
  echo "Could not read WIISPIN_VERSION from src/version.h" >&2
  exit 1
fi

grep -Fq "<version>$version</version>" hbc/meta.xml || {
  echo "hbc/meta.xml version does not match $version" >&2
  exit 1
}
grep -Fq "Current version: **$version**" README.md || {
  echo "README.md version does not match $version" >&2
  exit 1
}
grep -Fq "## v$version " CHANGELOG.md || {
  echo "CHANGELOG.md has no entry for $version" >&2
  exit 1
}

echo "Release version $version is consistent"
