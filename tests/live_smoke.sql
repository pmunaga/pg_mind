-- Checks against a real LLM. See "Testing" in README.md.
-- Every line should say ok. Small local models may miss one now and then.
\set ON_ERROR_STOP on
\pset tuples_only on
\pset format unaligned
LOAD 'pg_mind';
SET mi.on_error = 'error';
SELECT 'provider ' || current_setting('mi.provider') || ', model ' || coalesce(nullif(current_setting('mi.model'), ''), '(default)');
SELECT CASE WHEN mi_complete('', 'What is the capital of France? Answer with one word.') ILIKE '%paris%' THEN 'ok' ELSE 'CHECK' END || ' mi_complete';
SELECT CASE WHEN (mi_complete('', 'Ann is 34 years old. Give her age.', response_format => '{"schema": {"type": "object", "properties": {"age": {"type": "integer"}}}}')::jsonb ->> 'age') = '34' THEN 'ok' ELSE 'CHECK' END || ' mi_complete with a schema';
SELECT CASE WHEN mi_classify('The pasta was delicious', ARRAY['food', 'politics', 'sport']) = '{"labels": ["food"]}' THEN 'ok' ELSE 'CHECK' END || ' mi_classify';
SELECT CASE WHEN mi_filter('Paris is a city in France') AND NOT mi_filter('Paris is a city in Japan') THEN 'ok' ELSE 'CHECK' END || ' mi_filter';
SELECT CASE WHEN mi_sentiment('I love this phone. It is wonderful.') #>> '{categories,0,sentiment}' = 'positive' THEN 'ok' ELSE 'CHECK' END || ' mi_sentiment';
SELECT CASE WHEN mi_extract('Ada Lovelace was born in London.', '{"city": "Place of birth?"}'::jsonb) #>> '{response,city}' ILIKE '%london%' THEN 'ok' ELSE 'CHECK' END || ' mi_extract';
SELECT CASE WHEN mi_redact('Please write to joe@example.com today.', ARRAY['EMAIL']) = 'Please write to [EMAIL] today.' THEN 'ok' ELSE 'CHECK' END || ' mi_redact';
SELECT CASE WHEN mi_translate('Guten Morgen', '', 'en') ILIKE '%good morning%' THEN 'ok' ELSE 'CHECK' END || ' mi_translate';
SELECT CASE WHEN mi_agg(x, 'Which fruit is mentioned most often? Answer with one word.') ILIKE '%apple%' THEN 'ok' ELSE 'CHECK' END || ' mi_agg' FROM (VALUES ('apple'), ('pear'), ('apple'), ('apple')) v(x);
SELECT CASE WHEN mi_summarize_agg(x) ILIKE ANY (ARRAY['%late%', '%slow%', '%deliver%', '%ship%']) THEN 'ok' ELSE 'CHECK' END || ' mi_summarize_agg' FROM (VALUES ('The delivery was late.'), ('Shipping was slow.'), ('My parcel came a week late.')) v(x);
-- Not every LLM has embeddings. An error that says "not supported" is correct then.
\set ON_ERROR_STOP off
SELECT CASE WHEN array_length(mi_embed('', 'a cat sleeps'), 1) > 0 THEN 'ok' ELSE 'CHECK' END || ' mi_embed';
SELECT CASE WHEN mi_multi_embed('', 'a cat sleeps') #> '{value,0,embedding,0}' IS NOT NULL THEN 'ok' ELSE 'CHECK' END || ' mi_multi_embed';
SELECT CASE WHEN mi_similarity('a cat sleeps', 'a kitten naps') > mi_similarity('a cat sleeps', 'stock prices fell') THEN 'ok' ELSE 'CHECK' END || ' mi_similarity';
