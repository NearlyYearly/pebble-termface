# Pebble SDK build/emulator environment.
# Everything runs in here; nothing is installed on the host.
#
# Every input is pinned: the base image and uv by digest, pebble-tool and the
# SDK by version. These are the versions the face was last built and verified
# with. Bump them deliberately -- change the pin, rebuild, re-run the emulator
# screenshots -- rather than letting "latest" drift underneath a build.
FROM debian:bookworm-slim@sha256:3783cc01769c7b2b1b83a5c5ad96c815348e28ed7da68e2e3687004faa906251

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates curl git \
        python3 python3-venv \
        nodejs npm \
        libsdl2-2.0-0 libglib2.0-0 libpixman-1-0 zlib1g libsndio7.0 \
        libfreetype6 fontconfig \
    && rm -rf /var/lib/apt/lists/*

# uv, from its own image rather than `curl | sh`, so it is pinned like the rest.
COPY --from=ghcr.io/astral-sh/uv:0.13.6@sha256:af22a52f5eafef3d78e551599d405c02df61919d18028f0cea8eda93bc9986d0 /uv /uvx /usr/local/bin/

# Run as the host user so build artifacts are not left root-owned.
ARG UID=1000
ARG GID=1000
RUN groupadd -g "${GID}" pebble 2>/dev/null || true \
 && useradd -m -u "${UID}" -g "${GID}" -s /bin/bash pebble
USER pebble
ENV HOME=/home/pebble
ENV PATH="/home/pebble/.local/bin:${PATH}"

# Opt out of SDK analytics before the tool ever runs.
RUN mkdir -p "$HOME/.pebble-sdk" && touch "$HOME/.pebble-sdk/NO_TRACKING"
ENV PEBBLE_TOOL_NO_ANALYTICS=1

# The Core Devices SDK distribution: pebble-tool from PyPI, the SDK from
# sdk.repebble.com. Both pinned; `pebble sdk install latest` is deliberately
# not used.
ARG PEBBLE_TOOL_VERSION=5.1.2
ARG PEBBLE_SDK_VERSION=4.33.1
RUN uv tool install --python 3.11 "pebble-tool==${PEBBLE_TOOL_VERSION}"
RUN pebble sdk install "${PEBBLE_SDK_VERSION}"

WORKDIR /project
