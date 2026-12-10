# One image for every service (the command picks the binary). Multi-stage: build C++ + Go, then a
# slim runtime with only the shared libraries.
FROM ubuntu:24.04 AS build
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      build-essential cmake pkg-config libboost-dev libgrpc++-dev libprotobuf-dev protobuf-compiler-grpc \
      golang-go ca-certificates && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY CMakeLists.txt ./
COPY src src
COPY tests tests
RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j"$(nproc)"
COPY positions positions
RUN cd positions && CGO_ENABLED=0 go build -o /src/build/positions .

FROM ubuntu:24.04
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      libgrpc++1.51t64 libprotobuf32t64 procps curl && rm -rf /var/lib/apt/lists/*
COPY --from=build /src/build/gw /src/build/risk /src/build/matcher /src/build/mdpub /src/build/loadgen \
                  /src/build/positions /usr/local/bin/
COPY deploy/run.sh /usr/local/bin/run.sh
ENTRYPOINT ["/usr/local/bin/run.sh"]
