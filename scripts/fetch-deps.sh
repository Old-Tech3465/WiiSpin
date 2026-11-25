#!/bin/sh
set -eu
mkdir -p third_party
cd third_party
f() { curl -fsSL "$1" -o "$2"; echo "fetched $2"; }
f https://raw.githubusercontent.com/DaveGamble/cJSON/v1.7.18/cJSON.c cJSON.c
f https://raw.githubusercontent.com/DaveGamble/cJSON/v1.7.18/cJSON.h cJSON.h
f https://raw.githubusercontent.com/LoupVaillant/Monocypher/4.0.2/src/monocypher.c monocypher.c
f https://raw.githubusercontent.com/LoupVaillant/Monocypher/4.0.2/src/monocypher.h monocypher.h
f https://raw.githubusercontent.com/B-Con/crypto-algorithms/master/sha256.c sha256.c
f https://raw.githubusercontent.com/B-Con/crypto-algorithms/master/sha256.h sha256.h
f https://raw.githubusercontent.com/B-Con/crypto-algorithms/master/sha1.c sha1.c
f https://raw.githubusercontent.com/B-Con/crypto-algorithms/master/sha1.h sha1.h
# SHA-512 for CPACE-X25519-SHA512 (pairing code). Kept in its own translation
# unit: sha512.h and sha256.h both typedef WORD, at different widths.
f https://raw.githubusercontent.com/B-Con/crypto-algorithms/master/sha512.c sha512.c
f https://raw.githubusercontent.com/B-Con/crypto-algorithms/master/sha512.h sha512.h