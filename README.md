# pg_mind: AI functions for PostgreSQL

[![PGXN version](https://badge.fury.io/pg/pg_mind.svg)](https://pgxn.org/dist/pg_mind/)

**Give your Postgres a mind: AI in plain SQL, with local or cloud models.**

Classify, filter, extract, translate, redact, summarise and embed data with an LLM,
in plain SQL. `pg_mind` is an independent, open-source C extension. You choose the model: a
local one, or a hosted one.

**[See every function with an example on the website](https://pmunaga.github.io/pg_mind/)**

```sql
SELECT id, mi_classify(body, ARRAY['billing', 'bug', 'praise']) ->> 'labels' AS topic
FROM   tickets
WHERE  created > now() - interval '1 day'
AND    mi_filter('The customer sounds angry: ' || body);
```

| Provider | Setting | Runs |
|---|---|---|
| [Ollama](https://ollama.com) | `ollama` | locally |
| [llamafile](https://github.com/mozilla-ai/llamafile) | `llamafile` | locally |
| OpenAI | `openai` | hosted |
| Anthropic Claude | `anthropic` | hosted |
| Google Gemini | `gemini` | hosted |
| vLLM, LM Studio, llama.cpp, OpenRouter, Mistral, Groq, Azure OpenAI and others that speak the OpenAI protocol | `openai_compatible` | either |

## Functions

The prefix `mi_` is short for *mind*.

| Function | Does |
|---|---|
| `mi_complete` | answers a prompt, with files and JSON output if you like |
| `mi_classify` | assigns your categories |
| `mi_filter` | true or false, for use in `WHERE` |
| `mi_extract` | pulls out values by question or JSON schema |
| `mi_sentiment` | overall and per-aspect sentiment |
| `mi_summarize`, `mi_translate` | what they say |
| `mi_redact` | removes or locates personal data |
| `mi_agg`, `mi_summarize_agg` | aggregates over any number of rows |
| `mi_embed`, `mi_multi_embed`, `mi_similarity` | vectors, and how close two inputs are |
| `mi_transcribe`, `mi_parse_document` | audio and documents to text |
| `mi_count_tokens`, `to_file`, `prompt` | helpers |

The [user manual](docs/MANUAL.md) describes each one, all settings and
troubleshooting.

## Install

You need PostgreSQL 14 to 18 with its development files, a C compiler, and libcurl
7.66 or later with its headers.

```bash
# Debian, Ubuntu
sudo apt install build-essential postgresql-server-dev-17 libcurl4-openssl-dev
# macOS
brew install postgresql@17
```

Then install pg_mind from [PGXN](https://pgxn.org/dist/pg_mind/) with the
[PGXN client](https://pgxn.github.io/pgxnclient/). It builds the extension for you.
If installing needs root, as with most Linux packages, add `--sudo`:

```bash
pip install pgxnclient
pgxn install --sudo pg_mind
```

Or build from the source directory. If `pg_config` is not on your `PATH`, or belongs to
another version, add `PG_CONFIG=/path/to/pg_config` to both commands.

```bash
make
sudo make install
```

With Homebrew, leave out `sudo`. Then, as a superuser in your database:

```sql
CREATE EXTENSION pg_mind;
```

### With Docker

The image [`ghcr.io/pmunaga/pg_mind`](https://github.com/pmunaga/pg_mind/pkgs/container/pg_mind)
is the official [`postgres`](https://hub.docker.com/_/postgres) image with pg_mind added, so it
takes the same settings, such as `POSTGRES_PASSWORD`. pg_mind is already switched on in the main
database and in every database you create later. It runs on Intel and ARM, including Apple
silicon.

| Tag | PostgreSQL | pg_mind |
|---|---|---|
| `latest`, `1.1.1` | 17 | newest release, or 1.1.1 |
| `pg14` to `pg18` | 14 to 18 | newest release |
| `1.1.1-pg14` to `1.1.1-pg18` | 14 to 18 | 1.1.1 |

This container uses a llamafile that runs on your own computer, which a container reaches as
`host.docker.internal`:

```bash
docker run -d --name pg_mind -p 5433:5432 -e POSTGRES_PASSWORD=change-me \
  ghcr.io/pmunaga/pg_mind \
  -c mi.provider=llamafile -c mi.llamafile_base_url=http://host.docker.internal:8080/v1
```

```bash
docker exec -it pg_mind psql -U postgres -c "SELECT mi_complete('', 'Say hello');"
```

For a hosted LLM, pass its key as an environment variable, for example
`-e OPENAI_API_KEY=...` with `-c mi.provider=openai`. On Linux, add
`--add-host=host.docker.internal:host-gateway` to reach your own computer.

To build the image yourself, from GitHub or from the source directory, use
`docker build -t pg_mind https://github.com/pmunaga/pg_mind.git`. Add
`--build-arg PG_MAJOR=16`, for example, for a PostgreSQL version other than 17.

## Quick start

### With a local model

Install [Ollama](https://ollama.com), then fetch a chat model and an embedding model:

```bash
ollama pull llama3.2 && ollama pull nomic-embed-text
```

```sql
SET mi.provider = 'ollama';
SELECT mi_complete('', 'Name three uses of PostgreSQL.');
SELECT mi_sentiment('Great camera, terrible battery.', ARRAY['camera', 'battery']);
```

An empty model name means the configured default. Nothing leaves your machine.

### With OpenAI

Keys are set by a superuser and shown masked. Put the key where the statement log
cannot pick it up: in `postgresql.conf`, or in the server's `OPENAI_API_KEY`
environment variable.

```ini
# postgresql.conf
session_preload_libraries = 'pg_mind'
mi.openai_api_key = 'sk-...'
```

Reload the server, connect again, and try:

```sql
SELECT mi_complete('gpt-5-mini', 'Name three uses of PostgreSQL.');
```

For Claude, Gemini and others, see [Settings for each LLM](#settings-for-each-llm). You
can mix providers by writing the provider in front of the model:
`'anthropic::claude-opus-5-5'`, `'ollama::llama3.2'`.

### Let other users in

Calls cost money and can send data out, so only the extension's owner may run these
functions at first:

```sql
SELECT mi_grant_usage('analyst');
```

## Settings for each LLM

Pick your LLM and run its block in `psql` or pgAdmin, in a superuser session. Each
address shown is the default, except under "Any other server", so you can leave that
line out unless yours differs. Model names are examples; vendors retire models over time.

`SET` lasts until you disconnect. To keep the settings for everyone, put them into
`postgresql.conf` and reload the server. There, leave out `SET`, the semicolons and the
`--` comments:

```ini
session_preload_libraries = 'pg_mind'
mi.provider = 'ollama'
mi.model = 'llama3.2'
```

> **API keys:** a key typed into `SET` can end up in the server log and in your `psql`
> history. That may do for a quick try. Otherwise use `postgresql.conf` or the
> environment variable named in the block.

### Ollama (local, no key)

```sql
LOAD 'pg_mind';
SET mi.provider = 'ollama';
SET mi.ollama_base_url = 'http://localhost:11434';
SET mi.model = 'llama3.2';
SET mi.embedding_model = 'nomic-embed-text';
```

### llamafile (local, no key)

```sql
LOAD 'pg_mind';
SET mi.provider = 'llamafile';
SET mi.llamafile_base_url = 'http://localhost:8080/v1';
SET mi.temperature = 0;   -- optional: steadier answers
```

It uses whichever model the llamafile contains. Embeddings need a llamafile started with
`--embeddings`, and chat models usually need a pooling type too:

```bash
./model.llamafile --server --embeddings --pooling mean
```

### OpenAI

```sql
LOAD 'pg_mind';
SET mi.provider = 'openai';
SET mi.openai_base_url = 'https://api.openai.com/v1';
SET mi.openai_api_key = 'YOUR_OPENAI_KEY';   -- or the server's OPENAI_API_KEY
SET mi.model = 'gpt-5-mini';
SET mi.embedding_model = 'text-embedding-3-small';
SET mi.transcription_model = 'whisper-1';
```

### Claude (Anthropic)

```sql
LOAD 'pg_mind';
SET mi.provider = 'anthropic';
SET mi.anthropic_base_url = 'https://api.anthropic.com';
SET mi.anthropic_api_key = 'YOUR_ANTHROPIC_KEY';   -- or the server's ANTHROPIC_API_KEY
SET mi.model = 'claude-opus-5-5';
-- Claude has no embeddings, so use another provider for those
SET mi.embedding_model = 'ollama::nomic-embed-text';
```

### Gemini (Google)

```sql
LOAD 'pg_mind';
SET mi.provider = 'gemini';
SET mi.gemini_base_url = 'https://generativelanguage.googleapis.com/v1beta';
SET mi.gemini_api_key = 'YOUR_GEMINI_KEY';   -- or the server's GEMINI_API_KEY
SET mi.model = 'gemini-flash-latest';
SET mi.embedding_model = 'gemini-embedding-001';
```

### Any other server that speaks the OpenAI protocol

```sql
LOAD 'pg_mind';
SET mi.provider = 'openai_compatible';
SET mi.openai_compatible_base_url = 'http://localhost:8000/v1';   -- see the table
SET mi.openai_compatible_api_key = 'YOUR_KEY';                    -- leave out if it needs none
SET mi.model = 'YOUR_MODEL';                                      -- required
SET mi.embedding_model = 'YOUR_EMBEDDING_MODEL';                  -- if it has one
-- SET mi.structured_output = 'prompt';   -- if it does not support JSON schemas
```

| Server | `mi.openai_compatible_base_url` | Key |
|---|---|---|
| vLLM | `http://localhost:8000/v1` | only if you set one |
| LM Studio | `http://localhost:1234/v1` | only if you set one |
| llama.cpp server | `http://localhost:8080/v1` | only if you set one |
| OpenRouter | `https://openrouter.ai/api/v1` | yes |
| Mistral | `https://api.mistral.ai/v1` | yes |
| Groq | `https://api.groq.com/openai/v1` | yes |
| DeepSeek | `https://api.deepseek.com/v1` | yes |
| Azure OpenAI | `https://YOUR_RESOURCE.openai.azure.com/openai/v1` | `SET mi.extra_headers = '{"api-key": "YOUR_KEY"}';` instead of the API key line |

### Mock LLM (for testing, no LLM needed)

Start it with `python3 tests/mock_llm.py --port 8099`. It pretends to be Ollama, hence the
different port:

```sql
LOAD 'pg_mind';
SET mi.provider = 'ollama';
SET mi.ollama_base_url = 'http://127.0.0.1:8099';
```

### Check that it works

```sql
SHOW mi.provider;
SELECT mi_complete('', 'What is the capital of France? Answer with one word.');
```

If the LLM cannot do what you ask, such as embeddings with Claude, you get an error that says
so. The manual lists
[what works with which provider](docs/MANUAL.md#what-works-with-which-provider).

If the result is `NULL`, the warning says why; pgAdmin shows it under **Messages**. When
you switch to another LLM, open a new session, or run `RESET ALL` first, so that no model
name or address is left over.

## Testing

### 1. The automated suite

It needs Python 3, but no API key, network or existing database. It starts a
temporary PostgreSQL server and a mock LLM, and removes both afterwards.

```bash
make test PG_CONFIG=/path/to/pg_config
```

If installing needs `sudo`, run `sudo make install` first, then:

```bash
PG_CONFIG=/path/to/pg_config tests/run_tests.sh
```

It ends with `All 20 tests passed`. When something fails, the differences are printed
and kept in `tests/out/`.

### 2. By hand, without an LLM

Start the mock in one terminal:

```bash
python3 tests/mock_llm.py --port 8099
```

In `psql`, as a superuser, pretend it is Ollama. It gives simple, predictable answers:

```sql
SET mi.provider = 'ollama';
SET mi.ollama_base_url = 'http://127.0.0.1:8099';
SELECT mi_filter('Paris is in France');                                -- t
SELECT mi_classify('I like cooking', ARRAY['travel', 'cooking']);      -- {"labels": ["cooking"]}
SELECT mi_redact('Write to joe@example.com');                          -- Write to [EMAIL]
SELECT mi_complete('m', '<<STATUS 400>>');                             -- NULL and a warning
```

### 3. With a real LLM

This script asks easy questions and checks the answers. Choose the provider with
`PGOPTIONS`; it works with whatever you have configured. With a hosted provider it
makes about 15 small, billed requests.

```bash
PGOPTIONS="-c session_preload_libraries=pg_mind -c mi.provider=ollama" psql -d mydb -f tests/live_smoke.sql
```

## How the project is organised

Development is driven by the specification. Each requirement has an ID, and each ID
is named by at least one test; `make check-trace` verifies that.

| Path | Contents |
|---|---|
| [specs/constitution.md](specs/constitution.md) | principles |
| [specs/001-mi-functions/](specs/001-mi-functions/) | [spec](specs/001-mi-functions/spec.md), [plan](specs/001-mi-functions/plan.md), [tasks](specs/001-mi-functions/tasks.md), [provider contract](specs/001-mi-functions/contracts/providers.md) |
| `src/`, `sql/` | the extension |
| `tests/` | regression suite, mock LLM, live smoke test |

## Good to know

- Each call is an HTTP request, so a query takes about *rows × response time*. Filter
  with ordinary conditions first. The planner helps, because these functions are
  marked as expensive.
- A transaction stays open while it waits for the model. Work in batches on busy tables.
- Models make mistakes. `mi_redact` in particular is an aid, not a compliance guarantee.
- The [spec](specs/001-mi-functions/spec.md#design-choices-and-limits) lists design choices
  and what is not supported.

## Contributing and licence

See [CONTRIBUTING.md](CONTRIBUTING.md). Please report vulnerabilities as described in
[SECURITY.md](SECURITY.md). Released under the [PostgreSQL License](LICENSE).

Product and company names are trademarks of their owners and are used only to say what
`pg_mind` works with. This project is not affiliated with or endorsed by any of them.
