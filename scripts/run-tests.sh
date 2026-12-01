#!/bin/sh
# Host-side known-answer and flow tests for the pairing crypto.
# No devkitPPC needed.
set -eu
cd "$(dirname "$0")/.."

if [ ! -f third_party/monocypher.c ]; then
  sh scripts/fetch-deps.sh
fi

mkdir -p build-host
identity_test_dir=$(mktemp -d build-host/identity-test.XXXXXX)
trap 'rm -rf "$identity_test_dir"' EXIT HUP INT TERM

COMMON="-std=c99 -g -O2 -Wall -Itests/host -Isrc -Ithird_party"
LIBS="src/cpace.c src/f25519.c src/paircode.c src/hash512.c \
      src/crypto.c src/b64.c \
      third_party/monocypher.c third_party/sha256.c"

cc $COMMON tests/test_cpace.c $LIBS -o build-host/test_cpace
cc $COMMON tests/test_pairing.c src/pairing.c $LIBS -o build-host/test_pairing
cc $COMMON -DID_PATH="\"$identity_test_dir/identity.json\"" \
  tests/test_identity.c src/identity.c src/crypto.c src/b64.c \
  src/hash512.c src/noise.c third_party/cJSON.c \
  third_party/monocypher.c third_party/sha256.c \
  -o build-host/test_identity

./build-host/test_cpace
./build-host/test_pairing
./build-host/test_identity