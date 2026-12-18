# Changelog

This project follows [Semantic Versioning](https://semver.org).

## 1.1.1 – 2026-12-18

- **Added:** a `Dockerfile` for PostgreSQL 14 to 18 with pg_mind switched on.
- **Fixed:** when a provider or proxy answered an error with something other than JSON, such as
  an HTML page, the result was the internal error "errstart was not called" instead of the HTTP
  status and the page's text.
- pg_mind is on [PGXN](https://pgxn.org/dist/pg_mind/): `pgxn install pg_mind`.

To update, run `ALTER EXTENSION pg_mind UPDATE;` and open a new session. Nothing else changes.

## 1.1.0 – 2026-12-17

- **Changed:** what the chosen provider, server or model does not support now always raises
  SQLSTATE `0A000`, with a hint on what to do. Before, it usually gave `NULL` and a warning. To
  get the message in the result instead, use `return_error_details => true`.
- Requests that cannot work are no longer sent: embeddings and transcription with a Claude model,
  for example, and PDF files with llamafile.
- A server's own "not supported" reply is recognised and not retried.
- The manual shows what works with which provider, and how to start a llamafile for embeddings.
- Also tried with a real model now (Qwen3.5-0.8B in a llamafile): embeddings, similarity,
  `mi_summarize_agg`, and images in `mi_parse_document` and `mi_complete`.

To update, run `ALTER EXTENSION pg_mind UPDATE;` and open a new session.

Known limitations:

- OpenAI, Claude, Gemini and Ollama are still tested only against a mock server, and so are
  `mi_transcribe` and PDF files.
- Not every wording of "not supported" is known. One that is not recognised is reported as an
  ordinary HTTP error (`MI003`).

## 1.0.0 – 2026-12-16

First release.

- 15 AI functions: `mi_complete`, `mi_classify`, `mi_filter`, `mi_agg`, `mi_summarize_agg`,
  `mi_embed`, `mi_multi_embed`, `mi_extract`, `mi_sentiment`, `mi_summarize`, `mi_similarity`,
  `mi_transcribe`, `mi_parse_document`, `mi_redact`, `mi_translate`
- Helpers: `mi_count_tokens`, `to_file`, `prompt`, `mi_grant_usage`, `mi_revoke_usage`
- Providers: OpenAI, Anthropic Claude, Google Gemini, Ollama, llamafile, and any server that
  speaks the OpenAI protocol
- Configuration through PostgreSQL settings, with masked keys
- Tested on PostgreSQL 14 to 18 on Linux, and PostgreSQL 17 on macOS

Known limitations:

- Of the supported providers, only llamafile has been tried with a real model, and without
  embeddings. The others are tested against a mock server.
- `mi_redact` finds e-mail addresses, IP addresses, card numbers and international phone
  numbers itself. For names and everything else it depends on the model, and cannot notice
  what the model overlooks. Very small models often overlook something.
- PostgreSQL 14 accepts misspelled `mi.*` setting names without an error.
