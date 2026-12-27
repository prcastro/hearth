FROM debian:trixie-slim AS build

RUN apt-get update \
    && apt-get install -y --no-install-recommends ca-certificates clang curl git lld \
    && rm -rf /var/lib/apt/lists/*

RUN curl -fsSL https://raw.githubusercontent.com/anomalyco/blood/HEAD/tools/install/install.sh | sh

ENV PATH="/root/.blood/bin:${PATH}" \
    HEARTH_CLANG=clang

RUN blood toolchain install 0.0.25

ENV PATH="/root/.blood/toolchains/v0.0.25:${PATH}"

WORKDIR /src
COPY . .
RUN tools/build.sh --release

FROM scratch

COPY --from=build /src/bin/hearthd /hearthd
COPY --from=build /etc/ssl/certs/ca-certificates.crt /etc/ssl/certs/ca-certificates.crt

USER 65532:65532
VOLUME /data
ENV HEARTH_DATA_DIR=/data \
    HEARTH_LISTEN=0.0.0.0:8080
EXPOSE 8080
ENTRYPOINT ["/hearthd"]
