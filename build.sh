#!/bin/sh
set -e
VERSION=1.4.1
CC=${CC:-clang}
case $(uname -m) in x86_64) arch="-march=x86-64-v3 -maes -mpclmul" ;; *) arch="-march=armv8-a+crypto -mno-outline-atomics" ;; esac
rm -rf aux
mkdir -p $(find src -type d | sed 's#^#aux/#') aux/include
: > aux/include/stdlib.h
cat > aux/flags <<EOF
-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wmissing-prototypes -Wformat=2 -Wundef -Wcast-qual -Wdouble-promotion -Wvla -Watomic-implicit-seq-cst -Wshadow-header -Wtautological-type-limit-compare -Wimplicit-int-enum-cast -Werror -std=c2y -fdefer-ts -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -fno-math-errno -fno-pie -ftls-model=local-exec -O3 $arch
-Dappver=\\"$VERSION\\" -Duseragent=\\"Auxline/$VERSION\\" -Dvernum=$(echo $VERSION | sed 's/\./UL,/g')UL -Drelflag=${relflag:-0}
-Dgitrev=\\"$(tail -n1 .git/logs/HEAD | cut -d' ' -f2)\\" -Dgitbranch=\\"$(sed 's#ref: refs/heads/##' .git/HEAD)\\" -Dbuildms=$(date +%s)000ULL
--target=$(uname -m)-linux-musl --sysroot=aux -nostdlibinc -Iaux/include -include src/base.h -Isrc
EOF
build() { xargs -P "$(nproc)" -I{} "$CC" @aux/flags "$@" -c {} -o aux/{}.o; }
find src/audio src/codec src/crypto.c -name '*.c' | build &
audio=$!
echo src/libc/fmt.c | build -Os &
"$CC" -std=c23 -ffreestanding -fno-stack-protector -fno-jump-tables -mgeneral-regs-only -Os -c src/link.c -o aux/link.o
find src -name '*.c' ! -path 'src/audio/*' ! -path 'src/codec/*' ! -path src/crypto.c ! -path src/libc/fmt.c ! -path src/link.c | build -Oz
wait $audio
wait $!
tail -c +65 aux/link.o > aux/link
chmod +x aux/link
find aux/src -name '*.o' -exec cat {} + | ./aux/link check dialer threadrun - svchttp ytload loop worker nudge stopped - daveread freshkeys - encopus noinit mp3open - aacmore - decopus - unzip wrapstrip > aux/auxline
chmod +x aux/auxline
