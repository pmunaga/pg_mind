-- mi_summarize
\set VERBOSITY terse
\pset format unaligned
\pset tuples_only on
SET search_path = public, t;
SELECT mi_summarize(repeat('PostgreSQL is a database. ', 10));
SELECT t.mark();
SELECT t.is('FR-170 110 characters are returned unchanged', mi_summarize(repeat('é', 110)), repeat('é', 110));
SELECT t.is('FR-170 empty', mi_summarize(''), '');
SELECT t.is('FR-170 no request was made', t.count(), 0::bigint);
SELECT t.is('FR-170 111 characters are sent', mi_summarize(rpad('<<REPLY short>>', 111, '.')), 'short');
SELECT t.ok('FR-170 a longer summary is not used', mi_summarize(rpad('<<REPLY ' || repeat('y', 60) || '>>', 112, '.')) = repeat('y', 60));
SET mi.max_retries = 0;
SELECT t.is('FR-170 input wins when the summary is longer', mi_summarize(rpad('<<RAW {"choices": [{"message": {"content": "' || repeat('y', 200) || '"}}]}>>', 2000, '.')), repeat('y', 200));
SELECT t.is('FR-170 file', mi_summarize(to_file('@docs', 'invoice.txt')), 'MOCK: <document> Invoice 42 for Acme </document> Summarize this fi');
SELECT t.is('FR-300 NULL', mi_summarize(NULL::text), NULL);
SELECT t.is('FR-300 NULL file', mi_summarize(NULL::mi_file), NULL);
SELECT t.is('FR-023 details', mi_summarize('hi', true)::jsonb, '{"value": "hi", "error": null}'::jsonb);
SELECT t.is('FR-023 details on failure', mi_summarize(rpad('<<STATUS 400>>', 120, '.'), true)::jsonb, '{"value": null, "error": "openai returned HTTP 400: mock error 400"}'::jsonb);
