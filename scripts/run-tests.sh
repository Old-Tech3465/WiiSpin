#!/bin/sh
# Host-side known-answer tests for the pairing crypto. No devkitPPC needed.
set -eu
cd "$(dirname "$0")/.."

if [ ! -f third_party/monocypher.c ] || [ ! -f third_party/sha512.c ]; then
  sh scripts/fetch-deps.sh
fi

mkdir -p build-host
cc -std=c99 -g -O2 -Wall \
  -Itests/host -Isrc -Ithird_party \
  tests/test_cpace.c \
  src/cpace.c src/f25519.c src/paircode.c src/hash512.c \
  src/crypto.c src/b64.c \
  third_party/monocypher.c third_party/sha256.c third_party/sha512.c \
  -o build-host/test_cpace

./build-host/test_cpace