-- Transport, retries and the error model
\set VERBOSITY terse
\pset format unaligned
\pset tuples_only on
SET search_path = public, t;
-- retries
SELECT t.mark();
SELECT t.is('FR-020 retried after 503', mi_complete('m', '<<FLAKY 2 503>><<REPLY ok>>'), 'ok');
SELECT t.is('FR-020 two retries were made', t.count(), 3::bigint);
SELECT t.mark();
SELECT t.is('FR-020 retried after 429', mi_complete('m', '<<FLAKY 1 429>><<REPLY ok>>'), 'ok');
SELECT t.mark();
SELECT t.is('FR-020 gives up after max_retries', mi_complete('m', '<<STATUS 500>>', return_error_details => true)::jsonb ->> 'error', 'openai returned HTTP 500: mock error 500');
SELECT t.is('FR-020 three attempts', t.count(), 3::bigint);
SELECT t.mark();
SELECT t.is('FR-020 400 is not retried', mi_complete('m', '<<STATUS 400>>', return_error_details => true)::jsonb ->> 'error', 'openai returned HTTP 400: mock error 400');
SELECT t.is('FR-020 one attempt', t.count(), 1::bigint);
SET mi.max_retries = 0;
SELECT t.mark();
SELECT t.ok('FR-020 retries can be turned off', mi_complete('m', '<<STATUS 500>>', return_error_details => true)::jsonb ->> 'error' LIKE '%500%');
SELECT t.is('FR-020 one attempt with max_retries 0', t.count(), 1::bigint);
SELECT t.raises('FR-025 connection closed', $$SET mi.on_error = 'error'; SELECT mi_complete('m', '<<DROP>>')$$, 'MI002', 'request to openai failed%');
RESET mi.max_retries;

-- NULL, error or details
SELECT t.is('FR-022 NULL with a warning', mi_complete('m', '<<STATUS 400>>'), NULL);
SET mi.on_error = 'error';
SELECT t.raises('FR-022 raises when asked to', $$SELECT mi_complete('m', '<<STATUS 400>>')$$, 'MI003', 'openai returned HTTP 400: mock error 400');
SELECT t.is('FR-023 details win over on_error', mi_complete('m', '<<STATUS 400>>', return_error_details => true)::jsonb, '{"value": null, "error": "openai returned HTTP 400: mock error 400"}'::jsonb);
SELECT t.is('FR-023 details on success', mi_complete('m', '<<REPLY hi>>', return_error_details => true)::jsonb, '{"value": "hi", "error": null}'::jsonb);
RESET mi.on_error;
CREATE TABLE r(id int, x text);
INSERT INTO r VALUES (1, '<<REPLY one>>'), (2, '<<STATUS 400>>'), (3, '<<REPLY three>>');
SELECT t.is('FR-022 one bad row does not stop the others', (SELECT array_agg(mi_complete('m', x) ORDER BY id) FROM r), ARRAY['one', NULL, 'three']);
DROP TABLE r;

-- bad responses
SET mi.on_error = 'error';
SELECT t.raises('FR-025 body is not JSON', $$SELECT mi_complete('m', '<<RAW <html>oops</html>>')$$, 'MI004', '%not valid JSON%');
SELECT t.raises('FR-025 empty body', $$SELECT mi_complete('m', '<<RAW >>')$$, 'MI004');
SELECT t.raises('FR-025 body is a JSON scalar', $$SELECT mi_complete('m', '<<RAW 42>>')$$, 'MI004', '%no message text%');
SELECT t.raises('FR-025 NUL character in JSON', $$SELECT mi_complete('m', '<<RAW {"a": "\u0000"}>>')$$, 'MI004');
SELECT t.raises('FR-025 body is not UTF-8', $$SELECT mi_complete('m', '<<BADUTF8>>')$$, 'MI004', '%UTF-8%');
SELECT t.raises('FR-025 refusal', $$SELECT mi_complete('m', '<<REFUSE no>>')$$, 'MI005', 'openai declined the request: no');
SELECT t.raises('FR-025 empty input', $$SELECT mi_complete('m', E' \n ')$$, 'MI007', 'the input is empty');
SELECT t.raises('FR-027 redirect is not followed', $$SELECT mi_complete('m', '<<REDIRECT>>')$$, 'MI003', 'openai returned HTTP 302%');
SELECT t.raises('FR-025 error page that is not JSON', $$SELECT mi_complete('m', '<<PAGE 404>>')$$, 'MI003', 'openai returned HTTP 404: <html><body><h1>Not Found</h1></body></html>');
SELECT t.raises('FR-025 error page for an unsupported request', $$SELECT mi_complete('m', '<<PAGE 501>>')$$, '0A000', 'openai does not support this request (HTTP 501): <html>%');
SET mi.openai_api_key = 'sk-bad-key-9999';
SELECT t.raises('FR-025 rejected key', $$SELECT mi_complete('m', 'hi')$$, 'MI003', 'openai returned HTTP 401: invalid API key');
RESET mi.openai_api_key;
SET mi.openai_base_url = 'http://127.0.0.1:1/v1';
SELECT t.raises('FR-025 nobody listens', $$SELECT mi_complete('m', 'hi')$$, 'MI002', 'request to openai failed: %');
RESET mi.openai_base_url;

-- timeouts and cancels
SET mi.timeout_ms = 200;
SELECT t.mark();
SELECT t.raises('FR-021 timeout', $$SELECT mi_complete('m', '<<HANG 2>>')$$, 'MI002', '%timed out%');
SELECT t.is('FR-021 a timed-out request is not repeated', t.count(), 1::bigint);
RESET mi.timeout_ms;
RESET mi.on_error;
SET statement_timeout = 300;
SELECT t.raises('FR-021 statement_timeout cancels a request', $$SELECT mi_complete('m', '<<HANG 20>>', return_error_details => true)$$, '57014');
RESET statement_timeout;
SELECT t.is('FR-021 the session is usable after a cancel', mi_complete('m', '<<REPLY alive>>'), 'alive');
SET statement_timeout = 300;
SET mi.retry_backoff_ms = 20000;
SELECT t.raises('FR-021 cancel while waiting to retry', $$SELECT mi_complete('m', '<<STATUS 500>>')$$, '57014');
RESET statement_timeout;
RESET mi.retry_backoff_ms;
