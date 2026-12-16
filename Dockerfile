# syntax=docker/dockerfile:1
FROM alpine:edge AS base
ARG build_jobs
RUN apk add --no-cache clang lld compiler-rt llvm-libunwind-dev llvm-libunwind-static musl-dev linux-headers binutils cmake ninja-is-really-ninja git ca-certificates-bundle
ADD https://github.com/google/boringssl.git#main /tmp/boringssl
RUN set -eux; mkdir -p /opt/boringssl/lib; CC=clang CXX=clang++ cmake -S /tmp/boringssl -B /tmp/boringssl-build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DOPENSSL_SMALL=ON "-DCMAKE_EXE_LINKER_FLAGS=-static -fuse-ld=lld --rtlib=compiler-rt --unwindlib=libunwind" "-DCMAKE_C_FLAGS=-ffunction-sections -fdata-sections" "-DCMAKE_CXX_FLAGS=-ffunction-sections -fdata-sections -fno-exceptions -fno-rtti"; cmake --build /tmp/boringssl-build --target ssl crypto --parallel "${build_jobs:-$(( ($(nproc) + 1) / 2 ))}"; cp -r /tmp/boringssl/include /opt/boringssl/; cp /tmp/boringssl-build/libssl.a /tmp/boringssl-build/libcrypto.a /opt/boringssl/lib/; cp /tmp/boringssl/LICENSE /opt/boringssl/LICENSE; rm -rf /tmp/boringssl /tmp/boringssl-build
FROM base AS deps
ADD https://github.com/ibireme/yyjson.git#master /tmp/yyjson
ADD https://github.com/madler/zlib.git#master /tmp/zlib
RUN set -eux; mkdir -p /opt/deps/include /opt/deps/lib /opt/deps/licenses; clang -O3 -DNDEBUG -fPIC -ffunction-sections -fdata-sections -DYYJSON_DISABLE_FILE=1 -DYYJSON_DISABLE_INCR_READER=1 -DYYJSON_DISABLE_UTILS=1 -DYYJSON_DISABLE_NON_STANDARD=1 -c /tmp/yyjson/src/yyjson.c -o /tmp/yyjson.o; ar rcs /opt/deps/lib/libyyjson.a /tmp/yyjson.o; cd /tmp/zlib; clang -std=c23 -O3 -DNDEBUG -fPIC -ffunction-sections -fdata-sections -c adler32.c crc32.c inflate.c inffast.c inftrees.c zutil.c; ar rcs /opt/deps/lib/libz.a adler32.o crc32.o inflate.o inffast.o inftrees.o zutil.o; cp /tmp/yyjson/src/yyjson.h zlib.h zconf.h /opt/deps/include/; cp /tmp/yyjson/LICENSE /opt/deps/licenses/yyjson; cd /; rm -rf /tmp/yyjson /tmp/zlib /tmp/yyjson.o
FROM base AS build
ARG relflag=OFF
WORKDIR /build
COPY . .
COPY --from=deps /opt/deps /opt/deps
RUN set -eux; CC=clang LDFLAGS="--rtlib=compiler-rt --unwindlib=libunwind -static -fuse-ld=lld" cmake -S . -B out -G Ninja -DCMAKE_BUILD_TYPE=Release -DOPENSSL_ROOT_DIR=/opt/boringssl -DCMAKE_PREFIX_PATH=/opt/deps -Drelflag="${relflag}"; cmake --build out --parallel "${build_jobs:-$(( ($(nproc) + 1) / 2 ))}"; cmake --install out --prefix /runtime/usr/local --strip
ADD https://raw.githubusercontent.com/kraj/musl/master/COPYRIGHT /runtime/usr/share/licenses/musl/COPYRIGHT
RUN set -eux; mkdir -p /runtime/etc/ssl/certs /runtime/usr/share/licenses/auxline /runtime/usr/share/licenses/boringssl /runtime/usr/share/licenses/yyjson; cp /etc/ssl/certs/ca-certificates.crt /runtime/etc/ssl/certs/; cp LICENSE /runtime/usr/share/licenses/auxline/; cp /opt/boringssl/LICENSE /runtime/usr/share/licenses/boringssl/; cp /opt/deps/licenses/yyjson /runtime/usr/share/licenses/yyjson/LICENSE
FROM build AS archive
ARG TARGETARCH
RUN set -eux; version=$(sed -n 's/^project(Auxline VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt); name="auxline-${version}-linux-${TARGETARCH}"; mkdir -p "/archive/$name/lib" "/archive/$name/licenses"; cp /runtime/usr/local/bin/auxline /runtime/etc/ssl/certs/ca-certificates.crt "/archive/$name/lib/"; cp -r /runtime/usr/share/licenses/boringssl /runtime/usr/share/licenses/musl /runtime/usr/share/licenses/yyjson "/archive/$name/licenses/"; cp LICENSE "/archive/$name/"; cp auxline.example.conf "/archive/$name/auxline.conf"; cp .github/launch "/archive/$name/auxline"; tar -czf "/archive/$name.tar.gz" -C /archive "$name"
FROM scratch AS bundle
COPY --from=archive /archive/*.tar.gz /
FROM scratch
LABEL org.opencontainers.image.title="Auxline" org.opencontainers.image.licenses="Apache-2.0"
COPY --from=build /runtime /
USER 1000:1000
ENV SSL_CERT_FILE=/etc/ssl/certs/ca-certificates.crt
EXPOSE 2777
ENTRYPOINT ["/usr/local/bin/auxline"]
