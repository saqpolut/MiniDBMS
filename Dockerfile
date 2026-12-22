FROM ubuntu:24.04 AS builder

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update \
    && apt-get install -y --no-install-recommends g++ nlohmann-json3-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /build

COPY src ./src
COPY include ./include

RUN g++ -std=c++17 -Wall -Wextra -O2 -pthread -Iinclude -o /build/db_server \
    src/server.cpp src/TcpServer.cpp src/TcpProtocol.cpp \
    src/dbService.cpp src/hashTable.cpp src/query.cpp

FROM ubuntu:24.04 AS runtime

RUN mkdir -p /data

COPY --from=builder /build/db_server /usr/local/bin/db_server

WORKDIR /data

EXPOSE 8080

CMD ["db_server", "--port", "8080"]