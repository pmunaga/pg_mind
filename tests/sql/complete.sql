-- mi_complete
\set VERBOSITY terse
\pset format unaligned
\pset tuples_only on
SET search_path = public, t;
SELECT mi_complete('m', 'Say hello');
SELECT t.is('FR-100 reply', mi_complete('m', '<<REPLY Bonjour>>'), 'Bonjour');
SELECT t.is('FR-300 NULL prompt', mi_complete('m', NULL::text), NULL);
SELECT t.is('FR-300 NULL prompt object', mi_complete('m', NULL::jsonb), NULL);
SELECT t.is('FR-300 NULL file', mi_complete('m', 'x', NULL::mi_file), NULL);
SELECT t.is('FR-301 multi-byte round trip', mi_complete('m', '<<REPLY Grüße 日本語 🐘 "quoted" \ back>>'), 'Grüße 日本語 🐘 "quoted" \ back');
SELECT t.is('FR-100 line breaks are kept', mi_complete('m', E'<<REPLY a\n\tb>>'), E'a\n\tb');
SELECT t.is('FR-100 long prompt', length(mi_complete('m', '<<REPLY ' || repeat('x', 1000000) || '>>')), 1000000);
SELECT t.is('FR-100 empty reply is an empty string', mi_complete('m', '<<REPLY >>'), '');

SELECT t.is('FR-100 show_details', mi_complete('m', '<<REPLY hi>>', show_details => true)::jsonb - 'created', '{"choices": [{"messages": "hi"}], "model": "m-served", "usage": {"prompt_tokens": 11, "completion_tokens": 7, "total_tokens": 18}}'::jsonb);
SELECT t.ok('FR-100 created is now', abs((mi_complete('m', 'x', show_details => true)::jsonb ->> 'created')::bigint - extract(epoch FROM clock_timestamp())) < 60);

SELECT t.is('FR-100 structured output', mi_complete('m', '<<REPLY {"age": 5}>>', response_format => '{"schema": {"type": "object", "properties": {"age": {"type": "integer"}}}}')::jsonb, '{"age": 5}'::jsonb);
SELECT t.is('FR-100 structured output with details', mi_complete('m', '<<REPLY {"age": 5}>>', response_format => '{"type": "json", "schema": {"type": "object", "properties": {"age": {"type": "integer"}}}}', show_details => true)::jsonb -> 'structured_output', '[{"raw_message": {"age": 5}, "type": "json"}]'::jsonb);
SELECT t.is('FR-100 prompt object with a schema', mi_complete('m', prompt('{0}', '<<REPLY {"a": 1}>>'), response_format => '{"schema": {"type": "object"}}'), '{"a": 1}');
SELECT t.ok('FR-100 output that is not JSON', mi_complete('m', '<<REPLY sorry>>', response_format => '{"schema": {"type": "object"}}', return_error_details => true)::jsonb ->> 'error' LIKE 'model output is not valid JSON%');
SELECT t.is('FR-100 output that is not an object', mi_complete('m', '<<REPLY [1]>>', response_format => '{"schema": {"type": "object"}}', return_error_details => true)::jsonb ->> 'error', 'model output is not a JSON object');
-- nested schemas are completed for strict mode; what the user wrote is kept
SELECT mi_complete('m', 'x', response_format => '{"strict": false, "schema": {"type": "object", "properties": {"items": {"type": "array", "items": {"type": "object", "properties": {"b": {"type": "string"}, "c": {"$ref": "#/$defs/d"}}}}, "properties": {"type": "string"}}, "required": ["items"], "$defs": {"d": {"type": "object", "properties": {"e": {"type": "null"}}}}}}');
SELECT t.is('FR-013 nested schema', t.last() #> '{body,response_format,json_schema}', '{"name": "result", "strict": false, "schema": {"type": "object", "properties": {"items": {"type": "array", "items": {"type": "object", "properties": {"b": {"type": "string"}, "c": {"$ref": "#/$defs/d"}}, "required": ["b", "c"], "additionalProperties": false}}, "properties": {"type": "string"}}, "required": ["items"], "additionalProperties": false, "$defs": {"d": {"type": "object", "properties": {"e": {"type": "null"}}, "required": ["e"], "additionalProperties": false}}}}'::jsonb);

SELECT t.raises('FR-024 temperature range', $$SELECT mi_complete('m', 'x', '{"temperature": 3}'::jsonb)$$, '22023', 'temperature%');
SELECT t.raises('FR-024 temperature type', $$SELECT mi_complete('m', 'x', '{"temperature": "hot"}'::jsonb)$$, '22023');
SELECT t.raises('FR-024 top_p range', $$SELECT mi_complete('m', 'x', '{"top_p": 1.5}'::jsonb)$$, '22023');
SELECT t.raises('FR-024 max_tokens zero', $$SELECT mi_complete('m', 'x', '{"max_tokens": 0}'::jsonb)$$, '22023');
SELECT t.raises('FR-024 max_tokens fraction', $$SELECT mi_complete('m', 'x', '{"max_tokens": 1.5}'::jsonb)$$, '22023');
SELECT t.raises('FR-024 unknown parameter', $$SELECT mi_complete('m', 'x', '{"temprature": 0}'::jsonb)$$, '22023', 'unknown key "temprature" in model_parameters');
SELECT t.raises('FR-024 parameters must be an object', $$SELECT mi_complete('m', 'x', '[]'::jsonb)$$, '22023');
SELECT t.raises('FR-100 guardrails', $$SELECT mi_complete('m', 'x', '{"guardrails": true}'::jsonb)$$, '0A000');
SELECT t.is('FR-100 guardrails false is accepted', mi_complete('m', '<<REPLY y>>', '{"guardrails": false}'::jsonb), 'y');
SELECT t.raises('FR-024 format type', $$SELECT mi_complete('m', 'x', response_format => '{"type": "xml", "schema": {}}')$$, '22023');
SELECT t.raises('FR-024 format without schema', $$SELECT mi_complete('m', 'x', response_format => '{"type": "json"}')$$, '22023');
SELECT t.raises('FR-024 strict type', $$SELECT mi_complete('m', 'x', response_format => '{"schema": {}, "strict": 1}')$$, '22023');
SELECT t.is('FR-100 file with details', mi_complete('m', '<<REPLY pic>>', to_file('abc'::bytea, 'image/png'), return_error_details => true)::jsonb, '{"value": "pic", "error": null}'::jsonb);
