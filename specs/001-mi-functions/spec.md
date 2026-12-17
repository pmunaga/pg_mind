# Feature specification: MI functions

Status: implemented in 1.1.0. FR-028 is new in that version.

## Goal

Give PostgreSQL users a set of AI functions in SQL, running against an LLM of their
choice: a local one (llamafile, Ollama) or a hosted one (OpenAI, Claude,
Gemini, or anything that speaks the OpenAI protocol).

## User stories

- **US1** As an analyst, I classify, filter, translate and summarise rows in SQL.
- **US2** As a DBA, I choose the provider, endpoint, key and model with GUCs, and
  ordinary users can neither read the key nor redirect traffic.
- **US3** As a privacy-conscious user, I run everything against a local model.
- **US4** As a developer, I run the whole test suite offline, in one command.

## Functional requirements

### Configuration
| ID | Requirement |
|---|---|
| FR-001 | All settings are GUCs under `mi.`, readable with `SHOW` and settable with `SET`, `ALTER ROLE/DATABASE/SYSTEM` or `postgresql.conf`. |
| FR-002 | Endpoint, key, header, TLS and stage-directory settings can be changed only by a superuser (or a role granted `SET ON PARAMETER`). |
| FR-003 | API keys are masked when read, and hidden from roles without `pg_read_all_settings`. |
| FR-004 | Invalid values (bad URL scheme, out-of-range number, unknown enum value, non-object JSON, line breaks in header values) are rejected when set. Unknown `mi.*` names are rejected on PostgreSQL 15 and later; version 14 has no way to do so. |
| FR-005 | If a key GUC is empty, the provider's usual environment variable is used. A required key that is missing raises `MI001`. |

### Providers
| ID | Requirement |
|---|---|
| FR-010 | Providers: `openai`, `anthropic`, `gemini`, `ollama`, `llamafile`, `openai_compatible`. |
| FR-011 | A model may be written `provider::model`, overriding `mi.provider` for that call. |
| FR-012 | An empty model name uses the configured model, then the provider's built-in default. |
| FR-013 | Structured output uses the provider's native JSON-schema feature, or a prompt instruction when `mi.structured_output = 'prompt'`. |
| FR-014 | `mi.extra_body` is merged into every chat request, nested objects included. Its values win. |
| FR-015 | Models that wrap JSON in a code fence, or emit a leading `<think>` block, are handled. |

### Transport and errors
| ID | Requirement |
|---|---|
| FR-020 | Connection failures and HTTP 408, 409, 429 and 5xx other than 501 are retried up to `mi.max_retries` times with exponential backoff, honouring `Retry-After`. Other 4xx are not retried. |
| FR-021 | Requests obey `mi.timeout_ms` and can be cancelled (`statement_timeout`, `pg_cancel_backend`). |
| FR-022 | Row-level failures return `NULL` with a `WARNING` when `mi.on_error = 'null'` (default), or raise when `'error'`. |
| FR-023 | `return_error_details => true` yields `{"value": …, "error": …}` and never raises for a row-level failure. |
| FR-024 | Invalid arguments and missing configuration always raise. |
| FR-025 | Failures carry SQLSTATEs `MI001`–`MI007`, or `0A000` for what is not supported. |
| FR-026 | A refusal is an error (`MI005`). Truncated output is an error when JSON was required, otherwise a `WARNING`. |
| FR-027 | Redirects are not followed, and only `http`/`https` are allowed. |
| FR-028 | What a provider, server or model cannot do raises `0A000` with a hint, whatever `mi.on_error` says; only `return_error_details => true` returns it instead. No request is sent if the provider is known to lack the feature. If the server says so itself, the request is not repeated. |

### Functions
| ID | Requirement |
|---|---|
| FR-100 | `mi_complete` answers a prompt, a prompt plus file, or a prompt object, with `model_parameters`, `response_format`, `show_details`. |
| FR-110 | `mi_classify` returns `{"labels": […]}` holding only supplied categories; `single` and `multi` modes, descriptions, task description, examples. |
| FR-120 | `mi_filter` returns a boolean for a statement, a predicate plus file, or a prompt object. |
| FR-130 | `mi_agg` aggregates rows by an instruction, with no limit from the context window. |
| FR-131 | `mi_summarize_agg` summarises rows, with no limit from the context window. |
| FR-140 | `mi_embed` returns `real[]` for text or an image. |
| FR-141 | `mi_multi_embed` returns `{"error", "value": [{"embedding", …}]}` for text, image, audio or video. |
| FR-150 | `mi_extract` answers questions, or fills a JSON schema, from text or a file; optional `scores` and text `citation`. |
| FR-160 | `mi_sentiment` returns `overall` plus up to 10 named aspects. |
| FR-170 | `mi_summarize` summarises text or a file; input of 110 characters or fewer, or shorter than its summary, is returned unchanged. |
| FR-180 | `mi_similarity` returns cosine similarity in [-1, 1] of two texts or two images. |
| FR-190 | `mi_transcribe` transcribes audio, optionally by word or speaker. |
| FR-200 | `mi_parse_document` extracts text (`OCR`) or Markdown (`LAYOUT`, `AGENTIC`), optionally by page. |
| FR-210 | `mi_redact` replaces PII with `[CATEGORY]`, or lists spans in `detect` mode. Text outside PII is preserved byte for byte, and it fails closed: an incomplete result raises. |
| FR-211 | `mi_redact` also finds values with a fixed format itself, whether or not the model reports them: e-mail addresses, IP addresses, payment card numbers with a valid check digit, and phone numbers that start with `+`. |
| FR-220 | `mi_translate` translates, detecting the source language when it is `''`. |
| FR-230 | `mi_count_tokens` estimates input tokens locally, with no network call. |
| FR-240 | `prompt` builds `{"template", "args"}` and rejects placeholders without an argument. |
| FR-250 | `to_file` builds a file reference from a stage path, URL, metadata object or `bytea`. Stage paths cannot escape `mi.stage_dir`. |

### General
| ID | Requirement |
|---|---|
| FR-300 | A `NULL` input gives `NULL` without calling the provider. |
| FR-301 | Multi-byte text survives a round trip, and offsets count characters. |
| FR-302 | Nothing is executable by `PUBLIC`; `mi_grant_usage(role)` and `mi_revoke_usage(role)` manage access. |

## Design choices and limits

| Topic | Choice | Why |
|---|---|---|
| Return types | fixed per signature; JSON comes back as `jsonb`, or as JSON text where the function returns `text` | PostgreSQL functions have one return type per signature |
| Vectors | `real[]` | works without pgvector and casts to `vector` |
| Files | `mi_file`; a stage is a directory under `mi.stage_dir` | keeps file access inside directories the administrator chose |
| `guardrails` | rejected | no provider-neutral equivalent |
| Confidence scores | reported by the model, not calibrated | no portable source |
| File citations, `extract_images` | rejected | models do not return reliable coordinates |
| `mi_multi_embed` | one embedding per asset, not per clip | needs a segmenting media service |
| Unsupported features | raise by default, unlike other failures | the cause is the choice of model, so a `NULL` per row would only hide it |
| `mi_redact` row errors | raises, unless `return_error_details` | fail closed |

## Out of scope

Fine-tuning, evaluation and optimisation helpers, streaming, and batch APIs.
