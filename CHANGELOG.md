# Changelog

This project follows [Semantic Versioning](https://semver.org).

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
