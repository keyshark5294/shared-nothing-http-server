FROM ubuntu:24.04

RUN apt-get update && apt-get install -y \
    build-essential \
    cmake \
    gdb \
    git \
    ca-certificates \
    nlohmann-json3-dev \
    python3 \
    curl \
    wrk \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /workspace
