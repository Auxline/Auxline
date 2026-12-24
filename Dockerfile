# syntax=docker/dockerfile:1
FROM alpine:edge AS build
ARG build_jobs
RUN apk add --no-cache clang lld compiler-rt musl-dev binutils cmake ninja-is-really-ninja git
ARG relflag=OFF
WORKDIR /build
COPY . .
RUN set -eux; CC=clang LDFLAGS=--rtlib=compiler-rt cmake -S . -B out -G Ninja -DCMAKE_BUILD_TYPE=Release -Drelflag="${relflag}"; cmake --build out --parallel "${build_jobs:-$(( ($(nproc) + 1) / 2 ))}"; cmake --install out --prefix /runtime/usr/local --strip
ADD https://raw.githubusercontent.com/kraj/musl/master/COPYRIGHT /runtime/usr/share/licenses/musl/COPYRIGHT
RUN set -eux; mkdir -p /runtime/usr/share/licenses/auxline; cp LICENSE /runtime/usr/share/licenses/auxline/
FROM build AS archive
ARG TARGETARCH
RUN set -eux; version=$(sed -n 's/^project(Auxline VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt); name="auxline-${version}-linux-${TARGETARCH}"; mkdir -p "/archive/$name/lib" "/archive/$name/licenses"; cp /runtime/usr/local/bin/auxline "/archive/$name/lib/"; cp -r /runtime/usr/share/licenses/musl "/archive/$name/licenses/"; cp LICENSE "/archive/$name/"; cp auxline.example.conf "/archive/$name/auxline.conf"; cp .github/launch "/archive/$name/auxline"; tar -czf "/archive/$name.tar.gz" -C /archive "$name"
FROM scratch AS bundle
COPY --from=archive /archive/*.tar.gz /
FROM scratch
LABEL org.opencontainers.image.title="Auxline" org.opencontainers.image.licenses="Apache-2.0"
COPY --from=build /runtime /
USER 1000:1000
EXPOSE 2777
ENTRYPOINT ["/usr/local/bin/auxline"]
