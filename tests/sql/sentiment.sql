-- mi_sentiment
\set VERBOSITY terse
\pset format unaligned
\pset tuples_only on
SET search_path = public, t;
SELECT mi_sentiment('I love this great phone');
SELECT t.is('FR-160 aspects in the order asked for', mi_sentiment('The battery is bad', ARRAY['screen', 'battery']), '{"categories": [{"name": "overall", "sentiment": "negative"}, {"name": "screen", "sentiment": "unknown"}, {"name": "battery", "sentiment": "negative"}]}'::jsonb);
SELECT t.is('FR-160 aspect left out by the model', mi_sentiment('<<REPLY {"overall": "mixed"}>>', ARRAY['x']) #>> '{categories,1,sentiment}', 'unknown');
SELECT t.is('FR-160 overall may be named explicitly', jsonb_array_length(mi_sentiment('good', ARRAY['overall']) -> 'categories'), 1);
SELECT t.is('FR-160 empty array', jsonb_array_length(mi_sentiment('good', ARRAY[]::text[]) -> 'categories'), 1);
SELECT t.is('FR-300 NULL', mi_sentiment(NULL), NULL);
SELECT t.is('FR-023 details', mi_sentiment('good', return_error_details => true) -> 'error', 'null'::jsonb);
SELECT t.is('FR-160 no overall record', mi_sentiment('<<REPLY {}>>', return_error_details => true) ->> 'error', 'the model returned no overall sentiment');
SELECT t.is('FR-160 invented sentiment', mi_sentiment('<<REPLY {"overall": "angry"}>>', return_error_details => true) ->> 'error', 'the model returned an unknown sentiment "angry"');
SELECT t.is('FR-160 wrong shape', mi_sentiment('<<REPLY {"a": 1}>>', return_error_details => true) ->> 'error', 'the model returned no overall sentiment');
SELECT t.is('FR-160 10 aspects', jsonb_array_length(mi_sentiment('good', (SELECT array_agg('a' || i) FROM generate_series(1, 10) i)) -> 'categories'), 11);
SELECT t.raises('FR-160 11 aspects', $$SELECT mi_sentiment('good', (SELECT array_agg('a' || i) FROM generate_series(1, 11) i))$$, '22023');
SELECT t.is('FR-301 30 multi-byte characters', mi_sentiment('good', ARRAY[repeat('é', 30)]) #>> '{categories,1,name}', repeat('é', 30));
SELECT t.raises('FR-160 aspect too long', $$SELECT mi_sentiment('good', ARRAY[repeat('a', 31)])$$, '22023');
SELECT t.raises('FR-160 NULL aspect', $$SELECT mi_sentiment('good', ARRAY[NULL::text])$$, '22004');
SELECT t.raises('FR-160 blank aspect', $$SELECT mi_sentiment('good', ARRAY[' '])$$, '22023');
-- each aspect is a required member, so that a model cannot skip any
SELECT t.is('FR-160 names become keys', mi_sentiment('The battery life is bad', ARRAY['battery life', 'battery_life', 'écran', '2nd']) -> 'categories', '[{"name": "overall", "sentiment": "negative"}, {"name": "battery life", "sentiment": "negative"}, {"name": "battery_life", "sentiment": "unknown"}, {"name": "écran", "sentiment": "unknown"}, {"name": "2nd", "sentiment": "unknown"}]'::jsonb);
SELECT t.is('FR-160 all keys are required', t.last() #> '{body,response_format,json_schema,schema,required}', '["battery_life", "item_3", "cran", "item_5", "overall"]'::jsonb);
