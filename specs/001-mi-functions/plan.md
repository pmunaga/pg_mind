# Implementation plan

## Stack
C (C99, PGXS), libcurl, PostgreSQL 14–18. JSON uses the server's own `jsonb`.
Tests use `pg_regress` and a mock LLM written with the Python standard library.

## Layout
| File | Role |
|---|---|
| `src/guc.c` | settings, validation, masking |
| `src/http.c` | libcurl transport, retries, cancellation |
| `src/json.c` | JSON reading and building, schema normalisation |
| `src/provider.c` | request/response mapping for each provider; chat and embeddings |
| `src/file.c` | `mi_file`, stages, `to_file` |
| `src/prompt.c` | `prompt()` and template rendering |
| `src/functions.c` | text functions |
| `src/media.c` | transcription and document parsing |
| `src/agg.c` | aggregates |
| `src/tokens.c` | token estimate |
| `src/util.c` | error handling shared by all functions |

## Decisions

**D1. Errors.** Row-level failures are raised with SQLSTATE class `MI` and caught
at the SQL function boundary. Only that class (except `MI001`, configuration) and
`0A000` are caught. The latter is raised again, unless the caller asked for details. Catching without a subtransaction is safe here because the guarded code
touches only memory and libcurl: no locks, buffers, catalog writes or SPI.

**D2. Transport.** One libcurl handle per backend, reused for keep-alive. Callbacks
never call `palloc` or `ereport`; errors are raised after control returns from
libcurl. The progress callback watches for pending interrupts.

**D3. Who may change what.** If a user could change a base URL, they could send the
superuser's API key to their own server. Endpoints, keys and headers are therefore
`PGC_SUSET`. Provider, model and behaviour settings are `PGC_USERSET`.

**D4. Redaction.** The model is asked *what* is sensitive, not for rewritten text.
The extension finds each value in the input and replaces it. The rest cannot be
altered, and a value that cannot be found raises an error.
The extension also looks for values with a fixed format itself, because a model may
overlook them. These matchers are strict, so that they add few false positives.

**D5. One required member per question.** `mi_extract` and `mi_sentiment` ask for an
object with a required member for each question or aspect. With a list, small models
leave answers out, or return an empty list. The key is made from the name, as a telling
key gives better answers than a number, and is limited to ASCII letters, digits and
underscores, because providers may restrict property names. `mi_sentiment` asks for
`overall` last, after the single aspects.

**D6. Aggregation.** Rows are packed into chunks of `mi.agg_chunk_chars`. Each chunk
is answered, then partial answers are combined, repeatedly, until one remains. Every
pass combines at least two partial answers, so it terminates.

**D7. Overloads.** `return_error_details` is an ordinary default argument where the
result is `text` or `jsonb`. `mi_filter` and `mi_count_tokens` return scalar types, so
they have a separate overload returning `jsonb`.

**D8. Sampling parameters.** `mi.temperature` is not sent unless set, as several
current models reject it. It is never sent to Claude; an explicit `model_parameters`
value is passed through.
