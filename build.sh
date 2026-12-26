#!/bin/sh
set -e
VERSION=1.3.1
CC=${CC:-clang}
case $(uname -m) in x86_64) arch="-march=x86-64-v3 -maes -mpclmul" ;; *) arch="-march=armv8-a+crypto -mno-outline-atomics" ;; esac
rm -rf aux
mkdir -p $(find src -type d | sed 's#^#aux/#') aux/include/sys aux/include/arpa aux/include/netinet
for h in inttypes stdio stdlib string math threads unistd time errno signal sched poll fcntl endian netdb arpa/inet netinet/tcp sys/socket sys/eventfd sys/timerfd sys/epoll sys/sysinfo sys/resource sys/random sys/auxv; do echo '#include "libc/libc.h"' > aux/include/$h.h; done
cat > aux/flags <<EOF
-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wmissing-prototypes -Wformat=2 -Wundef -Wcast-qual -Wdouble-promotion -Wvla -Watomic-implicit-seq-cst -Wshadow-header -Wtautological-type-limit-compare -Wimplicit-int-enum-cast -Werror -std=c2y -fdefer-ts -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -fno-math-errno -fno-pie -ftls-model=local-exec -O3 $arch
-Dappver=\\"$VERSION\\" -Duseragent=\\"Auxline/$VERSION\\" -Dvernum=$(echo $VERSION | sed 's/\./UL,/g')UL -Drelflag=${relflag:-0}
-Dgitrev=\\"$(tail -n1 .git/logs/HEAD | cut -d' ' -f2)\\" -Dgitbranch=\\"$(sed 's#ref: refs/heads/##' .git/HEAD)\\" -Dbuildms=$(date +%s)000ULL
--target=$(uname -m)-linux-musl --sysroot=aux -nostdlibinc -Iaux/include -Isrc -Isrc/media -Isrc/media/audio/opus -Isrc/sources -Isrc/voice -Isrc/webcurl
EOF
build() { xargs -P "$(nproc)" -I{} "$CC" @aux/flags "$@" -c {} -o aux/{}.o; }
find src/media/audio src/media/codec src/crypto.c -name '*.c' | build &
audio=$!
echo src/libc/fmt.c | build -Os &
"$CC" -std=c23 -ffreestanding -fno-stack-protector -fno-jump-tables -mgeneral-regs-only -Os -c src/link.c -o aux/link.o
find src -name '*.c' ! -path 'src/media/audio/*' ! -path 'src/media/codec/*' ! -path src/crypto.c ! -path src/libc/fmt.c ! -path src/link.c | build -Oz
wait $audio
wait $!
tail -c +65 aux/link.o > aux/link
chmod +x aux/link
find aux/src -name '*.o' -exec cat {} + | ./aux/link check dialer threadrun - svchttp ytload loop worker nudge stopped - daveread freshkeys - encopus noinit mp3open - aacmore - decopus - unzip wrapstrip > aux/auxline
chmod +x aux/auxline
