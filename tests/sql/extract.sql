-- mi_extract
\set VERBOSITY terse
\pset format unaligned
\pset tuples_only on
SET search_path = public, t;
SELECT mi_extract('Ada Lovelace', '{"first": "First name?", "last": "Last name?"}'::jsonb);
SELECT t.is('FR-150 array of questions', mi_extract('Ada Lovelace', '["Who?"]'::jsonb), '{"error": null, "response": {"Who?": "Ada"}}'::jsonb);
SELECT t.is('FR-150 array of pairs', mi_extract('Ada Lovelace', '[["a", "First?"], ["b", "Last?"]]'::jsonb) -> 'response', '{"a": "Ada", "b": "Lovelace"}'::jsonb);
SELECT t.is('FR-150 unanswered question is null', mi_extract('<<REPLY {"b": ""}>>', '["a", "b"]'::jsonb) -> 'response', '{"a": null, "b": null}'::jsonb);
SELECT t.is('FR-150 a feature may be called schema', mi_extract('Ada', '{"schema": "Which schema?"}'::jsonb) -> 'response', '{"schema": "Ada"}'::jsonb);
SELECT t.is('FR-150 scores', mi_extract('Ada Lovelace', '["a"]'::jsonb, scores => true) -> 'scoring', '{"scores": {"a": {"score": 0.9}}}'::jsonb);
SELECT t.is('FR-150 scores are clamped', mi_extract('<<REPLY {"a": {"value": "x", "confidence": 95}}>>', '["a"]'::jsonb, scores => true) #>> '{scoring,scores,a,score}', '1');
SELECT t.is('FR-150 citation', mi_extract('Ada Lovelace', '["a", "b"]'::jsonb, citation => true) -> 'citations', '{"text_spans": {"a": [{"span-start": 0, "span-end": 3}], "b": [{"span-start": 4, "span-end": 12}]}}'::jsonb);
SELECT t.is('FR-301 citation counts characters', mi_extract('日本 é', '["a", "b"]'::jsonb, citation => true) #> '{citations,text_spans,b}', '[{"span-start": 3, "span-end": 4}]'::jsonb);
SELECT t.is('FR-150 quote that is not in the input', mi_extract('<<REPLY {"a": {"value": "x", "quote": "n\u006fpe"}}>>', '["a"]'::jsonb, citation => true) #> '{citations,text_spans,a}', '[]'::jsonb);
SELECT t.is('FR-150 schema', mi_extract('<<REPLY {"people": [{"name": "Ada"}]}>>', '{"schema": {"type": "object", "properties": {"people": {"type": "array", "items": {"type": "object", "properties": {"name": {"type": "string"}}}}}}}'::jsonb), '{"error": null, "response": {"people": [{"name": "Ada"}]}}'::jsonb);
SELECT t.is('FR-150 nested objects are made strict', t.last() #> '{body,response_format,json_schema,schema,properties,people,items}', '{"type": "object", "properties": {"name": {"type": "string"}}, "required": ["name"], "additionalProperties": false}'::jsonb);
SELECT t.is('FR-150 schema with scores and citation', mi_extract('Ada <<REPLY {"response": {"n": "Ada"}, "details": {"n": {"confidence": 0.5, "quote": "Ada"}}}>>', '{"schema": {"type": "object", "properties": {"n": {"type": "string"}}}}'::jsonb, true, true), '{"error": null, "response": {"n": "Ada"}, "scoring": {"scores": {"n": {"score": 0.5}}}, "citations": {"text_spans": {"n": [{"span-start": 0, "span-end": 3}]}}}'::jsonb);
SELECT t.is('FR-150 file', mi_extract(file => to_file('@docs', 'invoice.txt'), responseFormat => '["a"]') -> 'error', 'null'::jsonb);
SELECT t.is('FR-150 named arguments', mi_extract(text => 'Ada', responseFormat => '["a"]') #>> '{response,a}', 'Ada');
SELECT t.is('FR-300 NULL text', mi_extract(NULL::text, '["a"]'::jsonb), NULL);
SELECT t.is('FR-300 NULL format', mi_extract('x', NULL), NULL);
SELECT t.is('FR-150 failures are reported in the result', mi_extract('<<STATUS 400>>', '["a"]'::jsonb), '{"error": "openai returned HTTP 400: mock error 400", "response": null}'::jsonb);
SELECT t.is('FR-150 wrong shape', mi_extract('<<REPLY {"x": 1}>>', '["a"]'::jsonb) ->> 'error', 'the model answered none of the questions');
SET mi.on_error = 'error';
SELECT t.raises('FR-022 raises when asked to', $$SELECT mi_extract('<<STATUS 400>>', '["a"]'::jsonb)$$, 'MI003');
RESET mi.on_error;
SELECT t.raises('FR-150 empty object', $$SELECT mi_extract('x', '{}'::jsonb)$$, '22023', 'missing or empty response format');
SELECT t.raises('FR-150 empty array', $$SELECT mi_extract('x', '[]'::jsonb)$$, '22023');
SELECT t.raises('FR-150 scalar', $$SELECT mi_extract('x', '"a"'::jsonb)$$, '22023');
SELECT t.raises('FR-150 question is a number', $$SELECT mi_extract('x', '{"a": 1}'::jsonb)$$, '22023', 'invalid response format');
SELECT t.raises('FR-150 duplicate name', $$SELECT mi_extract('x', '["a", "a"]'::jsonb)$$, '22023', 'duplicate feature name found: a');
SELECT t.raises('FR-150 101 questions', $$SELECT mi_extract('x', (SELECT jsonb_agg('q' || i) FROM generate_series(1, 101) i))$$, '22023', 'too many questions: 101%');
SELECT t.raises('FR-150 schema with other questions', $$SELECT mi_extract('x', '{"schema": {"properties": {"a": {}}}, "b": "c"}'::jsonb)$$, '22023');
SELECT t.raises('FR-150 schema without properties', $$SELECT mi_extract('x', '{"schema": {"type": "object"}}'::jsonb)$$, '22023');
SELECT t.raises('FR-150 citation for a file', $$SELECT mi_extract(to_file('@docs', 'invoice.txt'), '["a"]'::jsonb, citation => true)$$, '0A000');
-- each question is a required member, so that a model cannot skip any
SELECT t.is('FR-150 names become keys', mi_extract('Ada Lovelace', '[["born in", "Where?"], ["born_in", "When?"], ["名", "Who?"]]'::jsonb) -> 'response', '{"born in": "Ada", "born_in": "Lovelace", "名": "Ada"}'::jsonb);
SELECT t.is('FR-150 all keys are required', t.last() #> '{body,response_format,json_schema,schema,required}', '["born_in", "item_2", "item_3"]'::jsonb);
SELECT t.is('FR-150 details are missing', mi_extract('<<REPLY {"response": {"n": "Ada"}}>>', '{"schema": {"type": "object", "properties": {"n": {"type": "string"}}}}'::jsonb, scores => true) ->> 'error', 'the model''s answer lacks the "details" object');
SELECT t.is('FR-150 100 questions', (SELECT count(*) FROM jsonb_object_keys(mi_extract('Ada', (SELECT jsonb_agg('q' || i) FROM generate_series(1, 100) i), true, true) -> 'response')), 100::bigint);
SELECT t.is('FR-150 an echoed question is no answer', mi_extract('Ada <<REPLY {"a": "Wh\u006f?"}>>', '{"a": "Who?"}'::jsonb) -> 'response', '{"a": null}'::jsonb);
SELECT t.is('FR-150 unless the input contains it', mi_extract('Who? <<REPLY {"a": "Who?"}>>', '{"a": "Who?"}'::jsonb) -> 'response', '{"a": "Who?"}'::jsonb);
