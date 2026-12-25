FROM alpine:edge AS build
RUN apk add --no-cache clang lld
ARG relflag
WORKDIR /build
COPY . .
RUN ./build.sh
FROM build AS archive
ARG TARGETARCH
RUN version=$(sed -n 's/^VERSION=//p' build.sh); name="auxline-${version}-linux-${TARGETARCH}"; mkdir -p "/archive/$name"; cp aux/auxline LICENSE "/archive/$name/"; cp auxline.example.conf "/archive/$name/auxline.conf"; tar -czf "/archive/$name.tar.gz" -C /archive "$name"
FROM scratch AS bundle
COPY --from=archive /archive/*.tar.gz /
FROM scratch
COPY --from=build /build/aux/auxline /usr/local/bin/
COPY LICENSE /usr/share/licenses/auxline
ENTRYPOINT ["/usr/local/bin/auxline"]
