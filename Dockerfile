# PostgreSQL with pg_mind installed.
#
#   docker build -t pg_mind .
#   docker build --build-arg PG_MAJOR=16 -t pg_mind:pg16 .
#
# PG_MAJOR can be 14 to 18. The image is the official postgres image plus
# pg_mind, so it takes the same environment variables (POSTGRES_PASSWORD ...).

ARG PG_MAJOR=17

FROM postgres:${PG_MAJOR}-bookworm AS build
ARG PG_MAJOR
RUN apt-get update \
 && apt-get install -y --no-install-recommends \
        build-essential "postgresql-server-dev-${PG_MAJOR}" libcurl4-openssl-dev \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY Makefile pg_mind.control ./
COPY src/ src/
COPY sql/ sql/
RUN make -j"$(nproc)" && make install DESTDIR=/out

FROM postgres:${PG_MAJOR}-bookworm
RUN apt-get update \
 && apt-get install -y --no-install-recommends libcurl4 ca-certificates \
 && rm -rf /var/lib/apt/lists/*
COPY --from=build /out/ /
COPY docker/initdb-pg_mind.sh /docker-entrypoint-initdb.d/10-pg_mind.sh
LABEL org.opencontainers.image.title="pg_mind" \
      org.opencontainers.image.description="PostgreSQL with pg_mind: AI functions in plain SQL" \
      org.opencontainers.image.source="https://github.com/pmunaga/pg_mind" \
      org.opencontainers.image.url="https://pmunaga.github.io/pg_mind/" \
      org.opencontainers.image.licenses="PostgreSQL"
