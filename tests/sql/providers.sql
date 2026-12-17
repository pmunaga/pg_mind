-- Wire format of each provider
\set VERBOSITY terse
\pset format unaligned
\pset tuples_only on
SET search_path = public, t;
-- models
SELECT mi_complete('gpt-x', 'hi');
SELECT t.is('FR-010 openai path', t.last() ->> 'path', '/v1/chat/completions');
SELECT t.is('FR-010 openai auth', t.last() #>> '{headers,authorization}', 'Bearer sk-test-openai-1234');
SELECT t.is('FR-010 openai body', t.last() -> 'body', '{"model": "gpt-x", "messages": [{"role": "user", "content": "hi"}]}'::jsonb);
SELECT mi_complete('anthropic::c', 'hi');
SELECT t.is('FR-010 anthropic path', t.last() ->> 'path', '/v1/messages');
SELECT t.is('FR-010 anthropic key', t.last() #>> '{headers,x-api-key}', 'sk-ant-test-5678');
SELECT t.is('FR-010 anthropic version', t.last() #>> '{headers,anthropic-version}', '2026-10-21');
SELECT t.is('FR-010 anthropic sends no bearer token', t.last() #>> '{headers,authorization}', NULL);
SELECT t.is('FR-010 anthropic body', t.last() -> 'body', '{"model": "c", "max_tokens": 16000, "messages": [{"role": "user", "content": [{"type": "text", "text": "hi"}]}]}'::jsonb);
SET mi.anthropic_beta = 'some-beta';
SELECT mi_complete('anthropic::c', 'hi');
SELECT t.is('FR-010 anthropic beta header', t.last() #>> '{headers,anthropic-beta}', 'some-beta');
SELECT mi_complete('gemini::g-1.5', 'hi');
SELECT t.is('FR-010 gemini path has no key', t.last() ->> 'path', '/v1beta/models/g-1.5:generateContent');
SELECT t.is('FR-010 gemini body', t.last() -> 'body', '{"contents": [{"role": "user", "parts": [{"text": "hi"}]}]}'::jsonb);
SELECT t.raises('FR-024 gemini model cannot change the path', $$SELECT mi_complete('gemini::../x?y', 'hi')$$, '22023');
SELECT mi_complete('ollama::llama3:8b', 'hi');
SELECT t.is('FR-010 ollama path, trailing slash removed', t.last() ->> 'path', '/api/chat');
SELECT t.is('FR-010 ollama body, colon kept in name', t.last() -> 'body', '{"model": "llama3:8b", "stream": false, "messages": [{"role": "user", "content": "hi"}]}'::jsonb);
SELECT t.is('FR-010 ollama needs no key', t.last() #>> '{headers,authorization}', NULL);
SELECT mi_complete('llamafile::', 'hi');
SELECT t.is('FR-010 llamafile default model', t.last() #>> '{body,model}', 'LLaMA_CPP');
SET mi.extra_headers = '{"api-key": "abc", "X-Org": 7}';
SELECT mi_complete('openai_compatible::openai/gpt', 'hi');
SELECT t.is('FR-010 compatible path', t.last() ->> 'path', '/custom/v1/chat/completions');
SELECT t.is('FR-010 slash kept in name', t.last() #>> '{body,model}', 'openai/gpt');
SELECT t.is('FR-010 extra header', t.last() #>> '{headers,api-key}', 'abc');
SELECT t.is('FR-010 extra numeric header', t.last() #>> '{headers,x-org}', '7');
SELECT mi_complete('gpt-x', 'hi');
SELECT t.is('FR-002 extra headers go only to openai_compatible', t.last() #>> '{headers,api-key}', NULL);

SELECT t.raises('FR-011 unknown provider prefix', $$SELECT mi_complete('acme::m', 'hi')$$, '22023', '%unknown provider%');
SELECT mi_complete('OLLAMA::m', 'hi');
SELECT t.is('FR-011 prefix ignores case', t.last() ->> 'path', '/api/chat');
SELECT mi_complete('', 'hi');
SELECT t.is('FR-012 built-in default', t.last() #>> '{body,model}', 'gpt-5-mini');
SET mi.model = 'my-model';
SELECT mi_complete(NULL, 'hi');
SELECT t.is('FR-012 configured default', t.last() #>> '{body,model}', 'my-model');
SET mi.model = 'ollama::my-local';
SELECT mi_complete('', 'hi');
SELECT t.is('FR-012 configured default with provider', t.last() ->> 'path', '/api/chat');
RESET mi.model;
SELECT t.raises('FR-012 no default for openai_compatible', $$SELECT mi_complete('openai_compatible::', 'hi')$$, 'MI001', '%no model%');
SELECT t.raises('FR-012 anthropic has no embeddings', $$SELECT mi_embed('anthropic::', 'hi')$$, '0A000', 'mi_embed is not supported by provider "anthropic"');

-- sampling options under each provider's names
SELECT mi_complete('gpt-x', 'hi', '{"temperature": 0, "top_p": 0.5, "max_tokens": 9}'::jsonb);
SELECT t.is('FR-100 openai options', (t.last() -> 'body') - 'messages' - 'model', '{"temperature": 0, "top_p": 0.5, "max_completion_tokens": 9}'::jsonb);
SELECT mi_complete('llamafile::x', 'hi', '{"temperature": 0, "top_p": 0.5, "max_tokens": 9}'::jsonb);
SELECT t.is('FR-100 llamafile options', (t.last() -> 'body') - 'messages' - 'model', '{"temperature": 0, "top_p": 0.5, "max_tokens": 9}'::jsonb);
SELECT mi_complete('gemini::g', 'hi', '{"temperature": 0, "top_p": 0.5, "max_tokens": 9}'::jsonb);
SELECT t.is('FR-100 gemini options', t.last() #> '{body,generationConfig}', '{"temperature": 0, "topP": 0.5, "maxOutputTokens": 9}'::jsonb);
SELECT mi_complete('ollama::g', 'hi', '{"temperature": 0, "top_p": 0.5, "max_tokens": 9}'::jsonb);
SELECT t.is('FR-100 ollama options', t.last() #> '{body,options}', '{"temperature": 0, "top_p": 0.5, "num_predict": 9}'::jsonb);
SET mi.temperature = 0.7;
SET mi.max_tokens = 50;
SELECT mi_complete('gpt-x', 'hi');
SELECT t.is('FR-100 defaults from settings', (t.last() -> 'body') - 'messages' - 'model', '{"temperature": 0.7, "max_completion_tokens": 50}'::jsonb);
SELECT mi_complete('anthropic::c', 'hi');
SELECT t.is('FR-100 mi.temperature is not sent to Claude', (t.last() -> 'body') - 'messages' - 'model', '{"max_tokens": 50}'::jsonb);
SELECT mi_complete('anthropic::c', 'hi', '{"temperature": 1}'::jsonb);
SELECT t.is('FR-100 explicit temperature is sent to Claude', t.last() #>> '{body,temperature}', '1');
RESET mi.temperature;
RESET mi.max_tokens;

-- structured output
CREATE TABLE fmt AS SELECT '{"type": "json", "schema": {"type": "object", "properties": {"a": {"type": "string"}}}}'::jsonb f,
    '{"type": "object", "properties": {"a": {"type": "string"}}, "required": ["a"], "additionalProperties": false}'::jsonb s;
SELECT mi_complete('gpt-x', 'hi', response_format => f) FROM fmt;
SELECT t.is('FR-013 openai schema', t.last() #> '{body,response_format}', jsonb_build_object('type', 'json_schema', 'json_schema', jsonb_build_object('name', 'result', 'strict', true, 'schema', s))) FROM fmt;
SELECT mi_complete('anthropic::c', 'hi', response_format => f) FROM fmt;
SELECT t.is('FR-013 anthropic schema', t.last() #> '{body,output_config}', jsonb_build_object('format', jsonb_build_object('type', 'json_schema', 'schema', s))) FROM fmt;
SELECT mi_complete('gemini::g', 'hi', response_format => f) FROM fmt;
SELECT t.is('FR-013 gemini schema', t.last() #> '{body,generationConfig}', jsonb_build_object('responseMimeType', 'application/json', 'responseJsonSchema', s)) FROM fmt;
SELECT mi_complete('ollama::g', 'hi', response_format => f) FROM fmt;
SELECT t.is('FR-013 ollama schema', t.last() #> '{body,format}', s) FROM fmt;
SET mi.structured_output = 'prompt';
SELECT mi_complete('gpt-x', 'say <<REPLY {"a": "b"}>>', response_format => f) FROM fmt;
SELECT t.is('FR-013 prompt mode sends no schema', t.last() #> '{body,response_format}', NULL);
SELECT t.ok('FR-013 prompt mode describes the schema', t.last() #>> '{body,messages,0,content}' LIKE '%JSON schema%"additionalProperties"%');
RESET mi.structured_output;

SET mi.extra_body = '{"reasoning_effort": "low", "model": "override"}';
SELECT mi_complete('gpt-x', 'hi');
SELECT t.is('FR-014 extra body is merged and wins', (t.last() -> 'body') - 'messages', '{"reasoning_effort": "low", "model": "override"}'::jsonb);
SET mi.extra_body = '{"options": {"num_ctx": 8192}, "keep_alive": "1h"}';
SELECT mi_complete('ollama::m', 'hi', '{"max_tokens": 5}'::jsonb);
SELECT t.is('FR-014 nested objects are merged', (t.last() -> 'body') - 'messages' - 'model', '{"stream": false, "options": {"num_predict": 5, "num_ctx": 8192}, "keep_alive": "1h"}'::jsonb);
SET mi.extra_body = '{"output_config": {"effort": "low"}}';
SELECT mi_complete('anthropic::c', 'hi', response_format => f) FROM fmt;
SELECT t.is('FR-014 an added option keeps the schema', t.last() #> '{body,output_config}', jsonb_build_object('effort', 'low', 'format', jsonb_build_object('type', 'json_schema', 'schema', s))) FROM fmt;
SET mi.extra_body = '{"broken": }';
SELECT t.raises('FR-014 malformed extra body raises', $$SELECT mi_complete('gpt-x', 'hi')$$, '22P02');
RESET mi.extra_body;

SELECT t.is('FR-015 code fence', mi_complete('m', E'<<REPLY ```json\n{"a": "x"}\n```>>', response_format => f), '{"a": "x"}') FROM fmt;
SELECT t.is('FR-015 prose around JSON', mi_complete('m', '<<REPLY Sure! {"a": "x"} Enjoy.>>', response_format => f), '{"a": "x"}') FROM fmt;
SELECT t.is('FR-015 think block removed', mi_complete('m', E'<<REPLY <think>\nhmm {1}\n</think>\n\nanswer>>'), 'answer');
SELECT t.is('FR-015 think block before JSON', mi_complete('m', '<<REPLY <think>{no}</think>{"a": "x"}>>', response_format => f), '{"a": "x"}') FROM fmt;
SELECT t.is('FR-015 unclosed think block is kept', mi_complete('m', '<<REPLY <think>hmm>>'), '<think>hmm');

-- the same behaviour on every provider
CREATE TABLE p AS SELECT unnest(ARRAY['openai', 'anthropic', 'gemini', 'ollama', 'llamafile']) p;
SELECT t.is('FR-010 reply from ' || p, mi_complete(p || '::m', '<<REPLY yes>>'), 'yes') FROM p;
SELECT t.is('FR-026 refusal from ' || p, (mi_complete(p || '::m', '<<REFUSE no way>>', return_error_details => true)::jsonb ->> 'error') LIKE p || ' declined the request%', true) FROM p WHERE p <> 'ollama';
SELECT t.is('FR-025 no message from ' || p, mi_complete(p || '::m', '<<EMPTY>>', return_error_details => true)::jsonb ->> 'error', 'the response from ' || p || ' contains no message text') FROM p;
SELECT t.ok('FR-026 truncated JSON from ' || p, mi_complete(p || '::m', '<<TRUNCATE {"a": >>', response_format => f, return_error_details => true)::jsonb ->> 'error' LIKE '%cut off%') FROM p, fmt;
SELECT t.is('FR-100 usage from ' || p, mi_complete(p || '::m', 'hi', show_details => true)::jsonb -> 'usage', '{"prompt_tokens": 11, "completion_tokens": 7, "total_tokens": 18}'::jsonb) FROM p;
SET client_min_messages = error;
SELECT t.is('FR-026 truncated text is returned by ' || p, mi_complete(p || '::m', '<<TRUNCATE part>>'), 'part') FROM p;
RESET client_min_messages;
SELECT mi_complete('m', '<<TRUNCATE part>>');
DROP TABLE p, fmt;
