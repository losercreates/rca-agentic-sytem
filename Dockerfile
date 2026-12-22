# Multi-stage build matching Ubuntu 24.04 WSL2 environment
FROM ubuntu:24.04 AS builder

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    cmake \
    ninja-build \
    pkg-config \
    libpq-dev \
    libpqxx-dev \
    libhiredis-dev \
    nlohmann-json3-dev \
    libspdlog-dev \
    libssl-dev \
    libcurl4-openssl-dev \
    libgtest-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app
COPY CMakeLists.txt CMakePresets.json ./
COPY include ./include
COPY src ./src
COPY tests ./tests

RUN cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DRCA_BUILD_TESTS=ON \
    && cmake --build build --parallel

FROM ubuntu:24.04 AS runtime

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    libpq5 \
    libpqxx-7.8t64 \
    libhiredis1.1.0 \
    libspdlog1.12 \
    libssl3t64 \
    libcurl4t64 \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --system --create-home --shell /usr/sbin/nologin rca

USER rca
WORKDIR /app
COPY --from=builder /app/build/rca_engine /usr/local/bin/rca_engine

ENTRYPOINT ["/usr/local/bin/rca_engine"]
CMD ["--health-check"]
