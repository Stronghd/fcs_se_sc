FROM ubuntu:24.04 AS build
RUN apt-get update && apt-get install -y --no-install-recommends \
    g++ cmake make pkg-config libcpp-httplib-dev nlohmann-json3-dev librabbitmq-dev libsqlite3-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /app
COPY CMakeLists.txt .
COPY src/ src/
RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --parallel 2

FROM ubuntu:24.04 AS runtime
RUN apt-get update && apt-get install -y --no-install-recommends \
    curl libcpp-httplib0.14t64 librabbitmq4 libsqlite3-0 \
    && rm -rf /var/lib/apt/lists/* \
    && install -d -o 10001 -g 10001 /data
USER 10001:10001

FROM runtime AS orders
COPY --from=build /app/build/orders /usr/local/bin/orders
ENTRYPOINT ["orders"]

FROM runtime AS payments
COPY --from=build /app/build/payments /usr/local/bin/payments
ENTRYPOINT ["payments"]

FROM runtime AS gateway
COPY --from=build /app/build/gateway /usr/local/bin/gateway
ENTRYPOINT ["gateway"]
