-- mi_filter
\set VERBOSITY terse
\pset format unaligned
\pset tuples_only on
SET search_path = public, t;
SELECT mi_filter('Paris is in France');
SELECT t.is('FR-120 false', mi_filter('Rome is in Spain'), false);
SELECT t.is('FR-120 file', mi_filter('Is this <<REPLY {"result": true}>> a cat?', to_file('abc'::bytea, 'image/png')), true);
SELECT t.is('FR-120 prompt object', mi_filter(prompt('{0} is in France', 'Paris')), true);
CREATE TABLE city(name text, big boolean);
INSERT INTO city VALUES ('Paris', true), ('Rome', true), ('Bonn', false), (NULL, true);
SELECT name FROM city WHERE mi_filter('Is this in France? ' || name) ORDER BY name;
SELECT t.mark();
SELECT count(*) FROM city WHERE mi_filter('x ' || name) AND NOT big;
SELECT t.is('FR-120 cheap conditions are evaluated first', t.count(), 1::bigint);
DROP TABLE city;
SELECT t.is('FR-300 NULL', mi_filter(NULL::text), NULL);
SELECT t.is('FR-300 NULL file', mi_filter('x', NULL::mi_file), NULL);
SELECT t.is('FR-023 text details', mi_filter('yes', true), '{"value": true, "error": null}'::jsonb);
SELECT t.is('FR-023 named argument', mi_filter('no', return_error_details => true), '{"value": false, "error": null}'::jsonb);
SELECT t.is('FR-023 details false', mi_filter('yes', false), 'true'::jsonb);
SELECT t.is('FR-023 file details', mi_filter('yes', to_file('abc'::bytea, 'image/png'), true), '{"value": true, "error": null}'::jsonb);
SELECT t.is('FR-023 prompt details', mi_filter(prompt('{0}', 'yes'), true), '{"value": true, "error": null}'::jsonb);
SELECT t.is('FR-120 wrong type', mi_filter('<<REPLY {"result": "yes"}>>', true), '{"value": null, "error": "the model returned no boolean \"result\""}'::jsonb);
SELECT t.is('FR-120 missing key', mi_filter('<<REPLY {}>>', true) ->> 'error', 'the model returned no boolean "result"');
SELECT mi_filter('<<REPLY {}>>');
SELECT mi_filter('');
