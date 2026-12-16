# Provider contract

| | Chat | Embeddings | Transcription | Structured output | Auth |
|---|---|---|---|---|---|
| `openai` | `POST /chat/completions` | `POST /embeddings` | `POST /audio/transcriptions` | `response_format.json_schema` | `Authorization: Bearer` |
| `openai_compatible`, `llamafile` | same | same | same | same | Bearer, if a key is set |
| `anthropic` | `POST /v1/messages` | none | none | `output_config.format` | `x-api-key` |
| `gemini` | `POST /models/{m}:generateContent` | `POST /models/{m}:embedContent` | through chat | `responseJsonSchema` | `x-goog-api-key` |
| `ollama` | `POST /api/chat` | `POST /api/embed` | none | `format` | Bearer, if a key is set |

## File support in chat
| | Text files | Images | PDF | Audio |
|---|---|---|---|---|
| `openai`, `openai_compatible`, `llamafile` | yes | yes | yes | wav, mp3 |
| `anthropic` | yes | yes | yes | no |
| `gemini` | yes | yes | yes | yes, and video |
| `ollama` | yes | yes | no | no |

Text files are inlined. What finally works also depends on the chosen model.

`http(s)` file URLs are passed on, never downloaded by the database server. That
works for images on OpenAI-style APIs and for images and PDFs on Claude.
