# pg_mind - AI functions for PostgreSQL
#
#   make && make install      build and install (needs libcurl headers)
#   make test                 install, then test on a temporary server with a mock LLM
#   make check-trace          every requirement in the spec is named by a test

EXTENSION   = pg_mind
MODULE_big  = pg_mind
OBJS        = src/util.o src/guc.o src/json.o src/http.o src/provider.o \
              src/file.o src/prompt.o src/functions.o src/media.o src/agg.o \
              src/tokens.o
DATA        = sql/pg_mind--1.0.0.sql sql/pg_mind--1.0.0--1.1.0.sql \
              sql/pg_mind--1.1.0--1.1.1.sql

REGRESS      = setup config providers errors files complete classify filter \
               sentiment summarize translate redact extract embed media agg \
               tokens encoding support security
REGRESS_OPTS = --inputdir=tests --outputdir=tests/out

CURL_CONFIG ?= curl-config
PG_CPPFLAGS  = $(shell $(CURL_CONFIG) --cflags)
SHLIB_LINK   = $(shell $(CURL_CONFIG) --libs)

PG_CONFIG   ?= pg_config
PGXS        := $(shell $(PG_CONFIG) --pgxs)
EXTRA_CLEAN  = tests/out

include $(PGXS)

$(OBJS): src/pg_mind.h

.PHONY: test check-trace
test: install
	PG_CONFIG="$(PG_CONFIG)" tests/run_tests.sh

check-trace:
	python3 scripts/check_trace.py
