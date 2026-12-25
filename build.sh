#!/bin/sh
set -e
VERSION=1.3.1
CC=${CC:-clang}
case $(uname -m) in x86_64) arch="-march=x86-64-v3 -maes -mpclmul" ;; *) arch="-march=armv8-a+crypto -mno-outline-atomics" ;; esac
rm -rf aux
find src -type d -exec mkdir -p aux/{} \;
cat > aux/flags <<EOF
-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wmissing-prototypes -Wformat=2 -Wundef -Wcast-qual -Wdouble-promotion -Wvla -Watomic-implicit-seq-cst -Wshadow-header -Wtautological-type-limit-compare -Wimplicit-int-enum-cast -Werror -std=c2y -fdefer-ts -ffunction-sections -fdata-sections -U_FORTIFY_SOURCE -fno-stack-protector -fno-stack-clash-protection -fno-asynchronous-unwind-tables -fno-math-errno -O3 $arch
-D_GNU_SOURCE -Dappver=\\"$VERSION\\" -Duseragent=\\"Auxline/$VERSION\\" -Dvernum=$(echo $VERSION | sed 's/\./UL,/g')UL -Drelflag=${relflag:-0}
-Dgitrev=\\"$(tail -n1 .git/logs/HEAD | cut -d' ' -f2)\\" -Dgitbranch=\\"$(sed 's#ref: refs/heads/##' .git/HEAD)\\" -Dbuildms=$(date +%s)000ULL
-Isrc -Isrc/media -Isrc/media/audio/opus -Isrc/sources -Isrc/voice -Isrc/webcurl
EOF
build() { xargs -P "$(nproc)" -I{} "$CC" @aux/flags "$@" -c {} -o aux/{}.o; }
find src/media/audio src/media/codec src/crypto.c -name '*.c' | build
find src -name '*.c' ! -path 'src/media/audio/*' ! -path 'src/media/codec/*' ! -path src/crypto.c ! -path src/fmt.c | build -Oz
echo src/fmt.c | build -Os
"$CC" -nostdlib -static -s -fuse-ld=lld -Wl,--gc-sections,--icf=all "$("$CC" -print-file-name=crt1.o)" $(find aux -name '*.o') -lc -o aux/auxline
