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
RUN blood pkg fetch && BLOOD_CC=/src/tools/cc blood build hearthd.main --release -o /hearthd && mkdir /empty

FROM debian:trixie-slim

COPY --from=build /hearthd /hearthd
COPY --from=build /etc/ssl/certs/ca-certificates.crt /etc/ssl/certs/ca-certificates.crt
COPY --from=build --chown=65532:65532 /empty /data
COPY tools/docker-entrypoint.sh /docker-entrypoint.sh

VOLUME /data
ENV HEARTH_DATA_DIR=/data \
    HEARTH_LISTEN=0.0.0.0:8080
EXPOSE 8080/tcp 8443/udp
ENTRYPOINT ["/bin/sh", "/docker-entrypoint.sh"]
