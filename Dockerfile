FROM ubuntu:24.04

RUN apt-get update && apt-get install -y \
    build-essential \
    cmake \
    gdb \
    git \
    nlohmann-json3-dev \
    python3 \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /workspace
