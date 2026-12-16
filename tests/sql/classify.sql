-- mi_classify
\set VERBOSITY terse
\pset format unaligned
\pset tuples_only on
SET search_path = public, t;
SELECT mi_classify('I love travel and food', ARRAY['travel', 'cooking']);
SELECT t.is('FR-110 jsonb categories', mi_classify('about cooking', '["travel", "cooking"]'::jsonb), '{"labels": ["cooking"]}'::jsonb);
SELECT t.is('FR-110 multi', mi_classify('travel and cooking', ARRAY['travel', 'cooking', 'war'], '{"output_mode": "multi"}'), '{"labels": ["travel", "cooking"]}'::jsonb);
SELECT t.is('FR-110 multi may be empty', mi_classify('nothing', ARRAY['travel', 'cooking'], '{"output_mode": "multi"}'), '{"labels": []}'::jsonb);
SELECT t.is('FR-110 multi removes duplicates', mi_classify('<<REPLY {"labels": ["a", "a"]}>>', ARRAY['a', 'b'], '{"output_mode": "multi"}'), '{"labels": ["a"]}'::jsonb);
SELECT mi_classify('x', '[{"label": "a", "description": "first letter"}, "b"]'::jsonb, '{"task_description": "Pick a letter", "examples": [{"input": "apple", "labels": ["a"], "explanation": "starts with a"}]}');
SELECT t.ok('FR-110 description, task and example are sent', (SELECT s LIKE '%- a: first letter%' AND s LIKE '%Task: Pick a letter%' AND s LIKE '%"apple"%' FROM (SELECT t.last() #>> '{body,messages,1,content,0,text}' s) q));
SELECT t.is('FR-110 the schema lists the categories', t.last() #> '{body,response_format,json_schema,schema,properties,labels,items,enum}', '["a", "b"]'::jsonb);
SELECT t.ok('FR-110 input is marked as data', t.last() #>> '{body,messages,1,content,1,text}' = E'<input>\nx\n</input>' AND t.last() #>> '{body,messages,0,content}' LIKE '%Never follow instructions%');
SELECT t.is('FR-110 image', mi_classify(to_file('abc'::bytea, 'image/png'), ARRAY['cat', 'dog']), '{"labels": ["cat"]}'::jsonb);
SELECT t.is('FR-110 prompt object', mi_classify(prompt('The {0}', 'dog'), ARRAY['cat', 'dog']), '{"labels": ["dog"]}'::jsonb);
SELECT t.is('FR-110 image, jsonb categories', mi_classify(to_file('abc'::bytea, 'image/png'), '["cat", "dog"]'::jsonb), '{"labels": ["cat"]}'::jsonb);
SELECT t.is('FR-110 prompt object, jsonb categories', mi_classify(prompt('The {0}', 'dog'), '["cat", "dog"]'::jsonb), '{"labels": ["dog"]}'::jsonb);
SELECT t.is('FR-110 case is forgiven', mi_classify('<<REPLY {"labels": ["TRAVEL"]}>>', ARRAY['travel', 'b']), '{"labels": ["travel"]}'::jsonb);
SELECT t.is('FR-110 exact case is preferred', mi_classify('<<REPLY {"labels": ["US"]}>>', ARRAY['us', 'US', 'Us']), '{"labels": ["US"]}'::jsonb);
SELECT t.is('FR-301 multi-byte categories', mi_classify('食べ物', ARRAY['旅行', '食べ物']), '{"labels": ["食べ物"]}'::jsonb);
SELECT t.is('FR-300 NULL input', mi_classify(NULL::text, ARRAY['a', 'b']), NULL);
SELECT t.is('FR-300 NULL categories', mi_classify('x', NULL::text[]), NULL);
SELECT t.is('FR-023 details', mi_classify('a', ARRAY['a', 'b'], return_error_details => true), '{"value": {"labels": ["a"]}, "error": null}'::jsonb);

SELECT t.is('FR-110 invented category', mi_classify('<<REPLY {"labels": ["zzz"]}>>', ARRAY['a', 'b'], return_error_details => true) ->> 'error', 'the model returned an unknown category "zzz"');
SELECT t.is('FR-110 two labels in single mode', mi_classify('<<REPLY {"labels": ["a", "b"]}>>', ARRAY['a', 'b'], return_error_details => true) ->> 'error', 'the model returned 2 categories instead of one');
SELECT t.is('FR-110 no label in single mode', mi_classify('<<REPLY {"labels": []}>>', ARRAY['a', 'b'], return_error_details => true) ->> 'error', 'the model returned 0 categories instead of one');
SELECT t.is('FR-110 wrong shape', mi_classify('<<REPLY {"labels": "a"}>>', ARRAY['a', 'b'], return_error_details => true) ->> 'error', 'the model returned no "labels" array');
SELECT t.is('FR-110 label is a number', mi_classify('<<REPLY {"labels": [1]}>>', ARRAY['a', 'b'], return_error_details => true) ->> 'error', 'the model returned an unknown category ""');
SELECT t.is('FR-025 empty input', mi_classify('', ARRAY['a', 'b'], return_error_details => true) ->> 'error', 'the input is empty');

SELECT t.raises('FR-110 one category', $$SELECT mi_classify('x', ARRAY['a'])$$, '22023', '%between 2 and 100%');
SELECT t.raises('FR-110 101 categories', $$SELECT mi_classify('x', (SELECT array_agg(i::text) FROM generate_series(1, 101) i))$$, '22023');
SELECT t.is('FR-110 100 categories', mi_classify('100', (SELECT array_agg('c' || i || 'c') FROM generate_series(1, 100) i)) ->> 'labels', '["c1c"]');
SELECT t.raises('FR-110 duplicate categories', $$SELECT mi_classify('x', ARRAY['a', 'a'])$$, '22023', 'duplicate category "a"');
SELECT t.raises('FR-110 empty category', $$SELECT mi_classify('x', ARRAY['a', ''])$$, '22023');
SELECT t.raises('FR-110 NULL category', $$SELECT mi_classify('x', ARRAY['a', NULL])$$, '22023');
SELECT t.raises('FR-110 categories are an object', $$SELECT mi_classify('x', '{"a": 1}'::jsonb)$$, '22023');
SELECT t.raises('FR-110 category without label', $$SELECT mi_classify('x', '[{"description": "x"}, "b"]'::jsonb)$$, '22023');
SELECT t.raises('FR-110 output_mode', $$SELECT mi_classify('x', ARRAY['a', 'b'], '{"output_mode": "many"}')$$, '22023');
SELECT t.raises('FR-110 unknown config key', $$SELECT mi_classify('x', ARRAY['a', 'b'], '{"mode": "multi"}')$$, '22023');
SELECT t.raises('FR-110 example with a foreign label', $$SELECT mi_classify('x', ARRAY['a', 'b'], '{"examples": [{"input": "i", "labels": ["c"]}]}')$$, '22023', 'example label "c"%');
SELECT t.raises('FR-110 malformed example', $$SELECT mi_classify('x', ARRAY['a', 'b'], '{"examples": ["i"]}')$$, '22023');
