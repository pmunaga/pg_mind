# pg_mind user manual

- [Concepts](#concepts)
- [Providers](#providers)
- [Settings](#settings)
- [Errors](#errors)
- [Function reference](#function-reference)
- [Files and stages](#files-and-stages)
- [Security and privacy](#security-and-privacy)
- [Performance and cost](#performance-and-cost)
- [Troubleshooting](#troubleshooting)
- [Upgrade and removal](#upgrade-and-removal)

## Concepts

**Models.** A model name is either plain, such as `gpt-5-mini`, and goes to
`mi.provider`, or has a provider in front: `ollama::llama3.2`. An empty string or
`NULL` means the default: `mi.model`, or else the provider's built-in default.
Functions that take no model use the default as well.

**Arguments.** Use PostgreSQL's named notation for options:
`mi_complete('', 'Hi', model_parameters => '{"temperature": 0}')`. If you pass JSON by
position, cast it: `mi_complete('', 'Hi', '{"temperature": 0}'::jsonb)`. Without the
cast, PostgreSQL may report that the function is not unique.

**NULL.** A `NULL` input gives `NULL`, without a request.

## Providers

| Provider | Default URL | Default chat model | Default embedding model | Transcription |
|---|---|---|---|---|
| `openai` | `https://api.openai.com/v1` | `gpt-5-mini` | `text-embedding-3-small` | `whisper-1` |
| `anthropic` | `https://api.anthropic.com` | `claude-opus-5-5` | – | – |
| `gemini` | `https://generativelanguage.googleapis.com/v1beta` | `gemini-flash-latest` | `gemini-embedding-001` | through chat |
| `ollama` | `http://localhost:11434` | `llama3.2` | `nomic-embed-text` | – |
| `llamafile` | `http://localhost:8080/v1` | the loaded model | the loaded model | – |
| `openai_compatible` | must be set | must be set | must be set | must be set |

Vendors retire models, so set `mi.model` yourself if a default stops working.

### What works with which provider

| Function | `openai` | `anthropic` | `gemini` | `ollama` | `llamafile` |
|---|---|---|---|---|---|
| All functions on text, except those below | yes | yes | yes | yes | yes |
| `mi_embed`, `mi_multi_embed`, `mi_similarity` on text | yes | **no** | yes | yes | if [started for it](#llamafile) |
| The same three on images | **no** | **no** | model | **no** | **no** |
| `mi_transcribe` | yes | **no** | yes | **no** | if you set `mi.transcription_model` |
| `mi_parse_document`, and files in other functions: text | yes | yes | yes | yes | yes |
| … images | model | yes | yes | model | model |
| … PDF | model | yes | yes | **no** | **no** |
| … audio | model | **no** | yes | **no** | model |

*model*: depends on the model you choose. `openai_compatible` is not in the table, because it
depends on the server; everything is sent, and the server decides.

Where the table says **no**, the function stops with an error and a hint, without sending
anything:

```text
ERROR:  mi_embed is not supported by provider "anthropic"
HINT:  Set mi.embedding_model to another provider's model, for example "openai::text-embedding-3-small".
```

If it depends on the model or the server, and the server replies that it cannot do this, you get
the same kind of error with the server's own explanation. See [Errors](#errors).

### Ollama

```sql
SET mi.provider = 'ollama';
SET mi.model = 'llama3.2';
-- Ollama's default context window is small; raise it for long texts
SET mi.extra_body = '{"options": {"num_ctx": 16384}}';
```

If PostgreSQL runs in a container, `localhost` is the container. Point
`mi.ollama_base_url` at the host, for example `http://host.docker.internal:11434`.

### llamafile

Start it as a server, for example `./model.llamafile --server --port 8080`, then:

```sql
SET mi.provider = 'llamafile';
SET mi.temperature = 0;      -- optional: steadier answers
```

The embedding functions (`mi_embed`, `mi_multi_embed`, `mi_similarity`) need a server that was
started for them. Chat models usually need a pooling type as well:

```bash
./model.llamafile --server --port 8080 --embeddings --pooling mean
```

We ran chat and embeddings together on such a server with Qwen3.5-0.8B. Chat models rate even
unrelated texts as fairly similar, so use `mi_similarity` to compare and rank, not as a
percentage. A dedicated embedding model usually separates texts better:
`SET mi.embedding_model = 'ollama::nomic-embed-text'`.

Very small models (around 1B parameters) make many mistakes. They are fine for trying things
out, but check the answers before you use them, above all those of `mi_redact`.

### Claude

```sql
SET mi.provider = 'anthropic';
SET mi.model = 'claude-opus-5-5';
-- optional: spend fewer tokens on simple tasks
SET mi.extra_body = '{"output_config": {"effort": "low"}}';
```

- Claude has no embeddings. Combine it with another provider:
  `SET mi.embedding_model = 'ollama::nomic-embed-text'`.
- `mi.temperature` is never sent, because current Claude models reject it.
- Claude may decline a request (`MI005`). To have Anthropic retry a declined request on
  another model, a superuser can set
  `mi.anthropic_beta = 'server-side-fallback-2026-07-01'` together with
  `mi.extra_body = '{"fallbacks": "default"}'`. Not every model supports this; Haiku
  does not.

### Other servers that speak the OpenAI protocol

```sql
SET mi.openai_compatible_base_url = 'https://openrouter.ai/api/v1';  -- superuser
SET mi.provider = 'openai_compatible';
SET mi.model = 'meta-llama/llama-3.3-70b-instruct';
-- for servers without JSON-schema support
SET mi.structured_output = 'prompt';
```

Set `mi.openai_compatible_api_key` as described under
[Security](#security-and-privacy). Servers that expect another header, such as Azure
OpenAI, take `mi.extra_headers = '{"api-key": "..."}'`.

## Settings

All are ordinary PostgreSQL settings. Read them with `SHOW mi.model` or
`SELECT * FROM pg_settings WHERE name LIKE 'mi.%'`. Change them with `SET`,
`ALTER ROLE ... SET`, `ALTER DATABASE ... SET`, `ALTER SYSTEM SET` or in
`postgresql.conf`.

The settings exist only once the library is loaded, which happens on the first call of
a function in a session. To have them from the start, add this to `postgresql.conf`:

```ini
session_preload_libraries = 'pg_mind'
```

or run `LOAD 'pg_mind';` as a superuser.

**Any user** can change these for their own session:

| Setting | Default | Meaning |
|---|---|---|
| `mi.provider` | `openai` | provider for plain model names |
| `mi.model` | empty | default chat model |
| `mi.embedding_model` | empty | default embedding model |
| `mi.transcription_model` | empty | default transcription model |
| `mi.max_tokens` | `0` | output limit per request; 0 leaves it to the provider (16000 for Claude, which needs one) |
| `mi.temperature` | `-1` | sampling temperature, 0 to 2; -1 sends none |
| `mi.timeout_ms` | `2min` | limit for one HTTP attempt |
| `mi.connect_timeout_ms` | `10s` | limit for connecting |
| `mi.max_retries` | `2` | retries after connection failures and HTTP 408, 409, 429 and 5xx, except 501 |
| `mi.retry_backoff_ms` | `500ms` | wait before the first retry, doubled each time; `Retry-After` is honoured |
| `mi.on_error` | `null` | `null` or `error`, see [Errors](#errors) |
| `mi.structured_output` | `native` | `prompt` describes the JSON schema in the prompt instead |
| `mi.extra_body` | empty | JSON object merged into every chat request |
| `mi.agg_chunk_chars` | `48000` | row data per request in aggregates; lower it for small local models |

PostgreSQL 14 accepts a misspelled name such as `mi.modell` without an error, and the setting
then has no effect. Later versions reject it.

**Superusers** only, or roles with `GRANT SET ON PARAMETER` (PostgreSQL 15 and later):

| Setting | Default | Meaning |
|---|---|---|
| `mi.<provider>_base_url` | see above | API address |
| `mi.<provider>_api_key` | empty | API key, masked when read. If empty, `OPENAI_API_KEY`, `ANTHROPIC_API_KEY` or `GEMINI_API_KEY` from the server's environment is used |
| `mi.extra_headers` | empty | JSON object of HTTP headers for `openai_compatible` |
| `mi.anthropic_version` | `2026-10-21` | API version header |
| `mi.anthropic_beta` | empty | beta header |
| `mi.stage_dir` | empty | directory that holds file stages; empty disables them |
| `mi.max_file_size` | `50MB` | largest file sent to a provider, at most 100MB |
| `mi.verify_tls` | `on` | verify certificates; keep it on |

`<provider>` is `openai`, `anthropic`, `gemini`, `ollama`, `llamafile` or
`openai_compatible`.

## Errors

**Mistakes in the call or the configuration always raise an error**: an unknown option, a
single category, a missing API key.

**What the chosen LLM cannot do always raises an error** (`0A000`), because it would fail for
every row: embeddings with Claude, for example, or a PDF file with Ollama. One unsupported file
among many therefore stops the query. To go on, use `return_error_details => true`, or select
the files by type first.

**Failures of a single row** are, by default, a `WARNING` and a `NULL` result, so that one
bad row does not end a long query. Change that with `SET mi.on_error = 'error'`.

To keep the reason next to the data, use `return_error_details => true`. The result is
then JSON with `value` and `error`:

```sql
SELECT mi_translate('Good morning', 'en', 'de', return_error_details => true)::jsonb ->> 'error';
SELECT mi_filter('Paris is in France', return_error_details => true) -> 'value';
```

`mi_extract` and `mi_multi_embed` report failures of a row in their own `error` member.
`mi_redact` always raises, unless you ask for details, so that unredacted text is never
mistaken for a clean result.

| SQLSTATE | Meaning |
|---|---|
| `0A000` | not supported by the provider, server or model (always raised) |
| `MI001` | configuration is missing (always raised) |
| `MI002` | no connection, or a timeout |
| `MI003` | the provider returned an HTTP error |
| `MI004` | the response is malformed, incomplete or fails validation |
| `MI005` | the model or a safety filter declined |
| `MI006` | a file cannot be read, or is not a recording |
| `MI007` | the input is empty |

Output that hits the token limit is an error where JSON was required. For plain text you
get the partial text and a warning.

## Function reference

### mi_complete

```text
mi_complete(model text, prompt text [, model_parameters jsonb] [, response_format jsonb]
            [, show_details boolean] [, return_error_details boolean]) → text
mi_complete(model text, prompt jsonb, ...same options...) → text
mi_complete(model text, predicate text, file mi_file [, model_parameters jsonb]
            [, return_error_details boolean]) → text
```

- `model_parameters`: `temperature` (0 to 2), `top_p` (0 to 1), `max_tokens`.
- `response_format`: `{"schema": {…JSON schema…}}`. Missing `required` and
  `additionalProperties` entries are filled in. Add `"strict": false` to relax OpenAI's
  strict mode.
- `show_details`: returns JSON text with the reply, model and token usage.

```sql
SELECT mi_complete('', 'Write a haiku about indexes.');

SELECT mi_complete('', 'Invent a person.', response_format => '{
         "schema": {"type": "object",
                    "properties": {"name": {"type": "string"}, "age": {"type": "integer"}}}}')::jsonb ->> 'name';

SELECT mi_complete('', 'Hello', show_details => true)::jsonb -> 'usage';

SELECT mi_complete('', prompt('Compare {0} and {1} in one line.', 'B-tree', 'GIN'));
```

### mi_classify

```text
mi_classify(input text | mi_file | jsonb, list_of_categories text[] | jsonb
            [, config_object jsonb] [, return_error_details boolean]) → jsonb
```

Takes 2 to 100 categories and returns `{"labels": [...]}`, holding only categories you
supplied. A category may be an object with `label` and `description`. `config_object` has
`output_mode` (`single` or `multi`), `task_description` and `examples`.

```sql
SELECT mi_classify('My card was charged twice', ARRAY['billing', 'bug', 'praise']);

SELECT mi_classify('Fast delivery but a broken box',
                   '[{"label": "shipping", "description": "speed and carrier"},
                     {"label": "packaging"}, {"label": "price"}]'::jsonb,
                   '{"output_mode": "multi", "task_description": "Topics in a shop review"}');
```

### mi_filter

```text
mi_filter(input text [, return_error_details boolean])
mi_filter(predicate text, file mi_file [, return_error_details boolean])
mi_filter(prompt jsonb [, return_error_details boolean])
```

Returns `boolean`, or `jsonb` in the form with `return_error_details`.

```sql
SELECT city FROM (VALUES ('Paris'), ('Rome')) v(city)
WHERE mi_filter(prompt('{0} is in France', city));
```

### mi_extract

```text
mi_extract(text text | file mi_file, responseformat jsonb
           [, scores boolean] [, citation boolean]) → jsonb
```

`responseformat` is an object of questions, an array of questions, an array of
`[name, question]` pairs (at most 100), or `{"schema": {…}}` for lists and tables. The
result is `{"error": …, "response": {…}}`. A question without an answer gives `null`.

`scores` adds the model's own confidence from 0 to 1; treat it as a hint. `citation`, for
text input only, adds the position of the supporting quote in characters.

```sql
SELECT mi_extract('Ada Lovelace was born in London in 1815.',
                  '{"name": "Who is this about?", "city": "Place of birth?"}'::jsonb,
                  citation => true);

SELECT mi_extract('Ann is 34. Bob is 28.', '{"schema": {"type": "object", "properties": {
         "people": {"type": "array", "items": {"type": "object", "properties": {
            "name": {"type": "string"}, "age": {"type": "integer"}}}}}}}'::jsonb) -> 'response';
```

### mi_sentiment

```text
mi_sentiment(text text [, categories text[]] [, return_error_details boolean]) → jsonb
```

Up to 10 aspects of at most 30 characters. Each sentiment is `positive`, `negative`,
`neutral`, `mixed` or `unknown`. `overall` always comes first.

```sql
SELECT c ->> 'name' AS aspect, c ->> 'sentiment' AS sentiment
FROM   jsonb_array_elements(mi_sentiment('Great camera, terrible battery.',
                                         ARRAY['camera', 'battery']) -> 'categories') c;
```

### mi_summarize

```text
mi_summarize(input text | mi_file [, return_error_details boolean]) → text
```

Text of 110 characters or fewer is returned as it is, as is text shorter than its summary.

### mi_translate

```text
mi_translate(text text, source_language text, target_language text
             [, return_error_details boolean]) → text
```

Languages are codes such as `en`, `de` or `pt-BR`. An empty source is detected.

```sql
SELECT mi_translate('Guten Morgen', '', 'en');
```

### mi_redact

```text
mi_redact(input text [, categories text[]] [, return_error_details boolean]
          [, mode text]) → text
```

Categories: `NAME`, `EMAIL`, `PHONE_NUMBER`, `DATE_OF_BIRTH`, `GENDER`, `AGE`, `ADDRESS`,
`NATIONAL_ID`, `PASSPORT`, `TAX_IDENTIFIER`, `PAYMENT_CARD_DATA`, `DRIVERS_LICENSE`,
`IP_ADDRESS`. The default is all of them. `mode => 'detect'` returns the positions as JSON,
counted in characters from 0, with `end` exclusive.

The model only names the sensitive values. The extension replaces them itself, so the rest
of your text stays exactly as it was. It also finds these on its own, even if the model
overlooks them: e-mail addresses, IP addresses, payment card numbers (14 to 19 digits with a
valid check digit), and phone numbers in international form, such as `+1 555 123 4567`.

**Everything else depends on the model, and the extension cannot notice what it overlooks:**
names, addresses, dates of birth, ID numbers, and phone numbers without a `+`. The text then
comes back with the value still in it and without an error. Very small models do this often:
Qwen3.5-0.8B missed at least one value in about half of our short test texts. Use a capable
model, and check samples of your own data before you rely on it. Use a local model if the
text must not leave your systems.

```sql
SELECT mi_redact('Mail joe@example.com or call +1 555 123 4567.');
SELECT mi_redact('Mail joe@example.com', ARRAY['EMAIL'], mode => 'detect')::jsonb -> 'spans';
```

### mi_agg and mi_summarize_agg

```text
mi_agg(expr text, instruction text) → text
mi_summarize_agg(expr text) → text
```

Aggregates. Rows that are `NULL` or blank are skipped, and no rows give `NULL`. Data that
does not fit into one request is processed in parts, whose results are then combined. Add
`ORDER BY` if the order of rows matters.

```sql
SELECT mi_agg(review, 'What do customers complain about most?')
FROM   (VALUES ('Too slow'), ('Slow again'), ('Nice colour')) v(review);
```

### mi_embed, mi_multi_embed, mi_similarity

```text
mi_embed(model text, input text | mi_file) → real[]
mi_multi_embed(model text, input text | mi_file [, options jsonb]) → jsonb
mi_similarity(input1, input2 [, config_object jsonb]) → double precision
```

With [pgvector](https://github.com/pgvector/pgvector), cast the result: `mi_embed('',
body)::vector`. Images need an `openai_compatible` server or a Gemini model with image
embeddings; audio and video need Gemini. `mi_multi_embed` returns one embedding for the
whole input.

`mi_similarity` takes two texts or two images, and `{"model": "…"}` as `config_object`.

```sql
SELECT array_length(mi_embed('', 'PostgreSQL'), 1) AS dimensions;
SELECT mi_similarity('a cat on a mat', 'a kitten on a rug');
```

### mi_transcribe

```text
mi_transcribe(audio_file mi_file [, options jsonb] [, return_error_details boolean]) → jsonb
```

`{"timestamp_granularity": "word"}` or `"speaker"` splits the result into segments. With
OpenAI, speaker labels use `gpt-4o-transcribe-diarize` when the model is `whisper-1`, and
word timestamps need `whisper-1`. Works with OpenAI, Gemini and compatible servers.

```text
SELECT mi_transcribe(to_file('@calls', 'monday.mp3'), '{"timestamp_granularity": "speaker"}');
```

### mi_parse_document

```text
mi_parse_document(file_object mi_file [, options jsonb] [, return_error_details boolean]) → jsonb
```

Reads PDF files and images with a vision model. Text files are returned directly, without a
request. Office formats are not supported; convert them to PDF first.

| Option | Meaning |
|---|---|
| `mode` | `OCR` (plain text, the default), `LAYOUT` (Markdown), `AGENTIC` (Markdown with figures described) |
| `page_split` | one entry per page |
| `page_filter` | `[{"start": 0, "end": 2}]`: pages counted from 0, `end` exclusive; implies `page_split` |

A long document can exceed the model's output limit. Process it in page ranges.

### mi_count_tokens

```text
mi_count_tokens(function_name text, [model_name text,] input_text text
                [, categories jsonb] [, options jsonb | return_error_details boolean])
mi_count_tokens('mi_similarity', text1, text2)
mi_count_tokens('mi_translate', input, source_language, target_language)
```

A quick local estimate of the input tokens, including the function's built-in
instructions. No request is made. Every model counts differently, so allow for a margin.

```sql
SELECT sum(mi_count_tokens('mi_sentiment', review))
FROM   (VALUES ('Too slow'), ('Nice colour')) v(review);
```

### prompt

`prompt(template, args...)` fills `{0}`, `{1}` and so on, and is accepted by `mi_complete`,
`mi_classify` and `mi_filter`. Arguments may be files. Other braces are left alone.

### Other functions

`mi_version()`, `mi_grant_usage(role)`, `mi_revoke_usage(role)`. `to_file` and `prompt` are
also available as `mi_to_file` and `mi_prompt`.

## Files and stages

`to_file` makes a file reference, of type `mi_file`, that can be stored in a column:

| Call | Source |
|---|---|
| `to_file('@docs', 'a/b.pdf')` or `to_file('@docs/a/b.pdf')` | a file on a stage |
| `to_file(photo, 'image/png')` | a `bytea` value and its type |
| `to_file('https://…/cat.jpg')` | a URL the provider fetches itself |
| `to_file(metadata jsonb)` | `CONTENT_TYPE`, `SIZE`, `ETAG`, `LAST_MODIFIED`, and `STAGE` with `RELATIVE_PATH`, or `URL` |

A stage is a directory on the database server. A superuser sets the parent directory, and
each directory directly below it is a stage:

```bash
sudo install -d -o postgres /srv/mi_stages/docs
```

```ini
mi.stage_dir = '/srv/mi_stages'
```

Every user who may run these functions can read every stage. Paths that lead out of a stage,
through `..` or symbolic links, are rejected.

The database server never downloads URLs. Only images (OpenAI style, Claude) and PDF files
(Claude) can be given by URL.

## Security and privacy

- **Your data goes to the provider.** Use Ollama or llamafile if it must stay with you.
- **Keys.** Prefer `postgresql.conf` or the server's environment. A key set with `SET` or
  `ALTER` can end up in the server log and the `psql` history. Avoid `ALTER DATABASE` and
  `ALTER ROLE` for keys: the catalog that stores them is readable by all users.
- **Access.** Use `mi_grant_usage('role')`. Users can choose providers and models, but not
  addresses or keys.
- **Prompt injection.** Text in your tables can contain instructions aimed at the model. The
  built-in prompts mark it as data and results are validated, but no such defence is
  complete. Do not let a model's answer alone decide on permissions or payments.

## Performance and cost

- Estimate first with `mi_count_tokens`, and try with `LIMIT`.
- Store results instead of recomputing them in views:

  ```text
  UPDATE tickets SET topic = mi_classify(body, ARRAY['billing', 'bug']) #>> '{labels,0}'
  WHERE  id IN (SELECT id FROM tickets WHERE topic IS NULL LIMIT 100);
  ```

- Requests run one after another within a process. Large scans can use parallel workers;
  `max_parallel_workers_per_gather` then limits the number of simultaneous requests.
- Use a small, fast model for `mi_filter` and `mi_classify`.

## Troubleshooting

| Symptom | Cause and remedy |
|---|---|
| `unrecognized configuration parameter "mi.…"` | The library is not loaded yet. Run `LOAD 'pg_mind'`, or set `session_preload_libraries` |
| `permission denied for function mi_…` | A superuser runs `SELECT mi_grant_usage('role')` |
| `no API key is configured` | Set the key and reload. The server sees its own environment, not your shell's |
| Every result is `NULL` | Read the warnings, or `SET mi.on_error = 'error'` |
| `… is not supported by provider …` | See [What works with which provider](#what-works-with-which-provider) |
| `Pooling type 'none' is not OAI compatible` | Start the llamafile with `--embeddings --pooling mean` |
| `request to ollama failed` | Ollama is not running, or not reachable from the database server |
| `HTTP 404` from Ollama | The model is not installed: `ollama pull <model>` |
| `HTTP 400` mentioning a schema | `SET mi.structured_output = 'prompt'` |
| `cut off at the token limit` | Raise `mi.max_tokens`; reasoning counts towards it |
| Timeouts with a local model | The first request loads the model. Raise `mi.timeout_ms` |
| `function mi_complete(…) is not unique` | Add `::jsonb`, or use named arguments |
| Parts of long texts are ignored by Ollama | Raise `num_ctx`, see [Ollama](#ollama); lower `mi.agg_chunk_chars` |

## Upgrade and removal

After installing a new version, run `ALTER EXTENSION pg_mind UPDATE;` in each database, and
open new sessions, since an open session keeps the old library.

**From 1.0.0 to 1.1.0:** what the LLM does not support now always raises `0A000`. Before, it gave
`NULL` and a warning, or error `MI001` or `MI006`. Check code that relies on those.

`DROP EXTENSION pg_mind;` removes it. Also take `pg_mind` out of `session_preload_libraries`.
