#!/bin/sh
set -eu
mkdir -p third_party
cd third_party
f() {
  url=$1 file=$2 expected=$3
  curl -fsSL "$url" -o "$file"
  actual=$(sha256sum "$file" | awk '{print $1}')
  if [ "$actual" != "$expected" ]; then
    rm -f "$file"
    echo "checksum mismatch for $file" >&2
    exit 1
  fi
  echo "verified $file"
}

# Immutable upstream commits with SHA-256 verification.
f https://raw.githubusercontent.com/DaveGamble/cJSON/acc76239bee01d8e9c858ae2cab296704e52d916/cJSON.c cJSON.c 75c51de8fa40ac9d7a99319c6330719bd692eb81c0a869265f3d4c682533f9b9
f https://raw.githubusercontent.com/DaveGamble/cJSON/acc76239bee01d8e9c858ae2cab296704e52d916/cJSON.h cJSON.h 0578cc29132912edbc88f83207a8fc76e5db3db0605497e909a9384ef3cc474b
f https://raw.githubusercontent.com/LoupVaillant/Monocypher/0d85f98c9d9b0227e42cf795cb527dff372b40a4/src/monocypher.c monocypher.c 02174117935699d418443c75a558a287deb06ef8cf7c1adced61d9047d2f323d
f https://raw.githubusercontent.com/LoupVaillant/Monocypher/0d85f98c9d9b0227e42cf795cb527dff372b40a4/src/monocypher.h monocypher.h fcaf6ed771358bb4f40fba016f6518ae86ec02b1b877d2cc35ad92d3a26fd7b3
f https://raw.githubusercontent.com/B-Con/crypto-algorithms/cfbde48414baacf51fc7c74f275190881f037d32/sha256.c sha256.c 4cbc93d30c28cee2a056d6f52cbce6e66ff9450f1d712ee4f59761b9b4486fad
f https://raw.githubusercontent.com/B-Con/crypto-algorithms/cfbde48414baacf51fc7c74f275190881f037d32/sha256.h sha256.h a946e621775fd8251624e77d19f25407c4b6074ab780027e5797b77c7acf79b5
f https://raw.githubusercontent.com/B-Con/crypto-algorithms/cfbde48414baacf51fc7c74f275190881f037d32/sha1.c sha1.c 7e5965e83bcafc361e31aff99136ba5ebae338448d4d33496e11e071ec437029
f https://raw.githubusercontent.com/B-Con/crypto-algorithms/cfbde48414baacf51fc7c74f275190881f037d32/sha1.h sha1.h b76cc80cfc7a760150f2d0047ad39673d472d09900115bf8361b4e30f398f5b8
f https://raw.githubusercontent.com/nothings/stb/6b5799bae8a1fe3792691ef4b72ae26434c3e799/stb_image.h stb_image.h dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020
# SHA-512 and HMAC-SHA-512 live in src/hash512.c: B-Con's repo has no sha512.c.