FROM ubuntu:24.04 AS build
RUN apt-get update && apt-get install -y --no-install-recommends \
    cmake g++ make pkg-config libcpp-httplib-dev nlohmann-json3-dev libsqlite3-dev libarchive-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /app
COPY CMakeLists.txt .
COPY src/ src/
RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --parallel 2

FROM ubuntu:24.04 AS runtime
RUN apt-get update && apt-get install -y --no-install-recommends \
    curl libcpp-httplib0.14t64 libsqlite3-0 libarchive13t64 \
    && rm -rf /var/lib/apt/lists/* \
    && install -d -o 10001 -g 10001 /data \
    && install -o 10001 -g 10001 /dev/null /data/.keep
ENV BIND_HOST=0.0.0.0
USER 10001:10001

FROM runtime AS store
COPY --from=build /app/build/store /usr/local/bin/store
ENV PORT=8081 DB_PATH=/data/store.sqlite
CMD ["store"]

FROM runtime AS analyze
COPY --from=build /app/build/analyze /usr/local/bin/analyze
ENV PORT=8082 DB_PATH=/data/analyze.sqlite
CMD ["analyze"]

FROM runtime AS gateway
COPY --from=build /app/build/gateway /usr/local/bin/gateway
COPY web/index.html /app/web/index.html
ENV PORT=8080 PAGE_PATH=/app/web/index.html
CMD ["gateway"]
