-- mi_count_tokens
\set VERBOSITY terse
\pset format unaligned
\pset tuples_only on
SET search_path = public, t;
SELECT t.mark();
SELECT t.is('FR-230 words', mi_count_tokens('mi_complete', 'Hello world'), 2);
SELECT t.is('FR-230 long word, number, punctuation', mi_count_tokens('mi_complete', 'internationalization 123456!'), 4 + 2 + 1);
SELECT t.is('FR-230 empty', mi_count_tokens('mi_complete', ''), 0);
SELECT t.is('FR-230 with model', mi_count_tokens('mi_complete', 'any', 'Hello world'), 2);
SELECT t.is('FR-301 CJK', mi_count_tokens('mi_embed', '日本語'), 3);
SELECT t.is('FR-301 Cyrillic', mi_count_tokens('mi_embed', 'мир'), 2);
SELECT t.ok('FR-230 instructions are included', mi_count_tokens('mi_sentiment', 'Hello') > 20);
SELECT t.is('FR-230 similarity takes two texts', mi_count_tokens('mi_similarity', 'Hello', 'big world'), 3);
SELECT t.is('FR-230 similarity ignores its options', mi_count_tokens('mi_similarity', 'Hello', 'big world', '{"model": "x"}'::jsonb), 3);
SELECT t.ok('FR-230 classify counts categories', mi_count_tokens('mi_classify', 'x', '["aaa", "bbb"]'::jsonb) > mi_count_tokens('mi_classify', 'x'));
SELECT t.ok('FR-230 classify counts options', mi_count_tokens('mi_classify', 'x', '["a"]'::jsonb, '{"task_description": "long text"}'::jsonb) > mi_count_tokens('mi_classify', 'x', '["a"]'::jsonb));
SELECT t.is('FR-230 translate', mi_count_tokens('mi_translate', 'Hello', 'en', 'de') - mi_count_tokens('mi_translate', 'Hello'), 2);
SELECT t.is('FR-230 details', mi_count_tokens('mi_complete', 'Hello', true), '{"value": 1, "error": null}'::jsonb);
SELECT t.is('FR-230 model and details', mi_count_tokens('mi_complete', 'm', 'Hello', true), '{"value": 1, "error": null}'::jsonb);
SELECT t.is('FR-300 NULL', mi_count_tokens('mi_complete', NULL), NULL);
SELECT t.is('FR-230 no network', t.count(), 0::bigint);
SELECT t.raises('FR-230 upper case', $$SELECT mi_count_tokens('MI_COMPLETE', 'x')$$, '22023', 'unsupported function name%');
SELECT t.raises('FR-230 unknown function', $$SELECT mi_count_tokens('mi_agg', 'x')$$, '22023');
SELECT t.raises('FR-230 too many texts', $$SELECT mi_count_tokens('mi_complete', 'a', 'b', 'c')$$, '22023');
