-- mi_agg and mi_summarize_agg
\set VERBOSITY terse
\pset format unaligned
\pset tuples_only on
SET search_path = public, t;
CREATE TABLE review(id int, product text, body text);
INSERT INTO review VALUES (1, 'a', 'good'), (2, 'a', 'bad'), (3, 'b', 'fine'), (4, 'c', NULL), (5, 'd', '  ');
SELECT t.mark();
SELECT product, mi_agg(body, '<<REPLY done>>' ORDER BY id) FROM review GROUP BY product ORDER BY product;
SELECT t.is('FR-130 one request per group with data', t.count(), 2::bigint);
SELECT mi_agg(body, 'List them' ORDER BY id) IS NOT NULL FROM review;
SELECT t.is('FR-130 rows and instruction are sent', t.last() #>> '{body,messages,1,content}', E'Task: List them\n\n<row>good</row>\n<row>bad</row>\n<row>fine</row>\n');
SELECT t.is('FR-130 no rows', (SELECT mi_agg(body, 'x') FROM review WHERE false), NULL);
SELECT t.is('FR-131 no rows', (SELECT mi_summarize_agg(body) FROM review WHERE false), NULL);
SELECT t.ok('FR-131 summary', (SELECT mi_summarize_agg(body ORDER BY id) LIKE 'MOCK: Task: Summarize the records%' FROM review));

-- more data than fits into one request
SET mi.agg_chunk_chars = 100;
SELECT t.mark();
SELECT t.ok('FR-130 many rows', (SELECT mi_agg(repeat('x', 40), 'Count' ORDER BY i) LIKE 'MOCK: Task: Count The records are intermediate%' FROM generate_series(1, 6) i));
SELECT t.ok('FR-130 several requests were made', t.count() > 3);
SELECT t.ok('FR-130 each request respects the limit or holds two partial results', (SELECT bool_and(length(r #>> '{body,messages,1,content}') < 700) FROM (SELECT r FROM t.requests() r OFFSET current_setting('mitest.mark')::int) q));
SELECT t.mark();
SELECT t.ok('FR-131 one long multi-byte row is split', (SELECT mi_summarize_agg(repeat('é', 200)) IS NOT NULL));
SELECT t.ok('FR-131 the pieces were sent', t.count() >= 4);
SELECT t.is('FR-130 ends although partial results are longer than a chunk', (SELECT mi_agg(repeat('x', 90), 'Go <<REPLY ' || repeat('z', 300) || '>>') FROM generate_series(1, 5)), repeat('z', 300));
RESET mi.agg_chunk_chars;

SELECT t.is('FR-130 as a window function', (SELECT array_agg(a ORDER BY id) FROM (SELECT id, mi_agg(body, '<<REPLY w>>') OVER (PARTITION BY product) a FROM review WHERE id < 4) q), ARRAY['w', 'w', 'w']);
SELECT t.raises('FR-130 instruction changes', $$SELECT mi_agg(body, product) FROM review$$, '22023', '%same for all rows%');
SELECT t.raises('FR-130 empty instruction', $$SELECT mi_agg(body, '') FROM review$$, '22023');
SELECT mi_agg(body, '<<STATUS 400>>') FROM review;
SET mi.on_error = 'error';
SELECT t.raises('FR-022 raises when asked to', $$SELECT mi_agg(body, '<<STATUS 400>>') FROM review$$, 'MI003');
SELECT t.raises('FR-130 not callable directly', $$SELECT mi_agg_finalfn(NULL)$$, '42883');
DROP TABLE review;
