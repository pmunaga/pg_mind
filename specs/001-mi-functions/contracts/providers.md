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
| `openai`, `openai_compatible` | yes | yes | yes | wav, mp3 |
| `llamafile` | yes | yes | no | wav, mp3 |
| `anthropic` | yes | yes | yes | no |
| `gemini` | yes | yes | yes | yes, and video |
| `ollama` | yes | yes | no | no |

Text files are inlined. What finally works also depends on the chosen model.

For embeddings, `gemini` takes images, audio, video and PDF, and `openai_compatible` takes
images. The other providers take text only.

`http(s)` file URLs are passed on, never downloaded by the database server. That
works for images on OpenAI-style APIs and for images and PDFs on Claude.

## Replies that mean "not supported"
HTTP 501, or an error response that contains one of these, is reported as `0A000` and not
retried (FR-028). The list is in `unsupported()` in `src/http.c`.

| Wording | Server | Checked against the real server |
|---|---|---|
| `not_supported_error`, `does not support embeddings`, `Pooling type 'none'`, `does not support audio input`, `audio input is not supported`, `unsupported content[].type` | llamafile, llama.cpp | yes |
| `image input is not supported`, `does not support image input` | llama.cpp | no |
| `missing data required for image input` | Ollama | no |
| `image_url is only supported by certain models` | OpenAI | no |
| `input modality is not enabled` | Gemini | no |
| `is not a multimodal model` | vLLM | no |

Any other wording is an ordinary HTTP error (`MI003`). Keep the list narrow: a complaint about
one row's data, such as a broken image, must not match.
