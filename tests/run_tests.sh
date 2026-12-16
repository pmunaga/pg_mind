#!/usr/bin/env bash
#
# Run the regression suite on a throw-away PostgreSQL server with a mock LLM.
# Needs python3, and the extension installed ("make install"). Leaves nothing
# behind, except tests/out when something fails.
#
set -euo pipefail

cd "$(dirname "$0")/.."
PG_CONFIG=${PG_CONFIG:-pg_config}
BIN=$("$PG_CONFIG" --bindir)
WORK=$(mktemp -d "${TMPDIR:-/tmp}/pg_mind.XXXXXX")
MOCK_PID=

cleanup() {
    "$BIN/pg_ctl" -D "$WORK/data" -m immediate -w stop >/dev/null 2>&1 || true
    [ -n "$MOCK_PID" ] && kill "$MOCK_PID" 2>/dev/null || true
    rm -rf "$WORK"
}
trap cleanup EXIT

# The server must not pick up real keys or a proxy from the environment.
unset OPENAI_API_KEY ANTHROPIC_API_KEY GEMINI_API_KEY
unset http_proxy https_proxy all_proxy HTTP_PROXY HTTPS_PROXY ALL_PROXY
export GEMINI_API_KEY=key-from-environment
export LC_ALL=C		# macOS refuses to start the server without a locale

python3 tests/mock_llm.py --port-file "$WORK/port" --capture "$WORK/capture" >/dev/null &
MOCK_PID=$!
disown
for _ in $(seq 100); do [ -s "$WORK/port" ] && break; sleep 0.1; done
MOCK="http://127.0.0.1:$(cat "$WORK/port")"

# Stages for the file tests
mkdir -p "$WORK/stages/docs/sub" "$WORK/stages/docs-private"
printf 'Invoice 42 for Acme' > "$WORK/stages/docs/invoice.txt"
printf '%%PDF-1.4 mock'      > "$WORK/stages/docs/report.pdf"
printf 'PNGDATA'             > "$WORK/stages/docs/sub/cat.png"
printf 'RIFFDATA'            > "$WORK/stages/docs/hello.wav"
printf ''                    > "$WORK/stages/docs/empty.txt"
printf 'bad \377 bytes'      > "$WORK/stages/docs/latin.txt"
head -c 20000 /dev/zero      > "$WORK/stages/docs/big.png"
printf 'secret'              > "$WORK/stages/docs-private/secret.txt"
printf 'secret'              > "$WORK/secret.txt"
ln -s "$WORK/secret.txt" "$WORK/stages/docs/link.txt"

PORT=$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])')
"$BIN/initdb" -D "$WORK/data" -U postgres -A trust -E UTF8 --locale=C -N >"$WORK/initdb.log" 2>&1 \
    || { cat "$WORK/initdb.log"; exit 1; }
cat >> "$WORK/data/postgresql.conf" <<CONF
listen_addresses = '127.0.0.1'
port = $PORT
unix_socket_directories = ''
fsync = off
session_preload_libraries = 'pg_mind'
mi.openai_base_url = '$MOCK/v1'
mi.openai_api_key = 'sk-test-openai-1234'
mi.anthropic_base_url = '$MOCK'
mi.anthropic_api_key = 'sk-ant-test-5678'
mi.gemini_base_url = '$MOCK/v1beta'
mi.ollama_base_url = '$MOCK/'
mi.llamafile_base_url = '$MOCK/v1'
mi.openai_compatible_base_url = '$MOCK/custom/v1'
mi.stage_dir = '$WORK/stages'
mi.max_file_size = '16kB'
mi.retry_backoff_ms = 1
mitest.capture = '$WORK/capture'
CONF
"$BIN/pg_ctl" -D "$WORK/data" -l "$WORK/server.log" -w start >/dev/null \
    || { cat "$WORK/server.log"; exit 1; }

export PGHOST=127.0.0.1 PGPORT=$PORT PGUSER=postgres
mkdir -p tests/out
if make installcheck PG_CONFIG="$PG_CONFIG" ${REGRESS:+REGRESS="$REGRESS"}; then
    status=0
else
    status=1
    [ -f tests/out/regression.diffs ] && cat tests/out/regression.diffs
    grep -E 'PANIC|FATAL|terminated by signal' "$WORK/server.log" || true
fi

# An expected file could have been generated from a failing run.
if grep -n '^NOT OK' tests/out/results/*.out; then
    echo "Some assertions failed." >&2
    status=1
fi
echo "$(cat tests/out/results/*.out | grep -c '^ok - ') assertions passed."
[ $status -eq 0 ] && rm -rf tests/out
exit $status
