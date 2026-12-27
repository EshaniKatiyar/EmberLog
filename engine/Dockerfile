FROM ubuntu:24.04 AS build
RUN apt-get update && apt-get install -y --no-install-recommends g++ cmake ninja-build libssl-dev libre2-dev && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY . .
RUN cmake -G Ninja -B /build && ninja -C /build && /build/emberlog_tests

FROM ubuntu:24.04
RUN apt-get update && apt-get install -y --no-install-recommends libre2-10 libssl3t64 ca-certificates && rm -rf /var/lib/apt/lists/* && useradd -u 10001 ember && mkdir /data && chown ember /data
COPY --from=build /build/emberlog /usr/local/bin/emberlog
USER ember
ENV DATA_DIR=/data PORT=7700
EXPOSE 7700
CMD ["emberlog", "serve"]