# x86_64 Linux build environment for the Jungle Games decompilation.
#
# The engine (engine/) is plain C11 + CMake and has no dependencies; SDL3 is
# only needed by the optional `jungle_player` executable, so it is installed
# here to keep the dev container identical to a full local build.
#
# Built and tested for linux/amd64. On an arm64 host build with
#   docker build --platform linux/amd64 -f .devcontainer/Dockerfile .
# (emulated, slower) or let the devcontainer use the native arch and accept
# that only the engine + tests, not SDL3, are verified there.
FROM debian:trixie-slim

ARG DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential \
        ca-certificates \
        cmake \
        ninja-build \
        pkg-config \
        git \
        gdb \
        valgrind \
        file \
        libsdl3-dev \
        python3 \
        python3-venv \
    && rm -rf /var/lib/apt/lists/*

# Unprivileged user; devcontainer features/UID remapping work from here.
ARG USERNAME=vscode
ARG USER_UID=1000
ARG USER_GID=1000
RUN groupadd --gid "${USER_GID}" "${USERNAME}" \
    && useradd --uid "${USER_UID}" --gid "${USER_GID}" -m -s /bin/bash "${USERNAME}"

USER ${USERNAME}
WORKDIR /workspaces/jungle-games-decomp
