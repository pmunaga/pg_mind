-- A database that is not UTF-8
\set VERBOSITY terse
\pset format unaligned
\pset tuples_only on
CREATE DATABASE mi_latin1 ENCODING 'LATIN1' TEMPLATE template0 LOCALE 'C';
\c mi_latin1
SET client_encoding = 'UTF8';
CREATE EXTENSION pg_mind;
SELECT CASE WHEN mi_complete('m', '<<REPLY Grüße>>') = 'Grüße' THEN 'ok' ELSE 'NOT OK' END || ' - FR-301 text is converted both ways';
SELECT CASE WHEN length(mi_complete('m', '<<REPLY Grüße>>')) = 5 THEN 'ok' ELSE 'NOT OK' END || ' - FR-301 each character is one character';
SELECT CASE WHEN mi_redact('é a@b.co', mode => 'detect')::jsonb #>> '{spans,0,start}' = '2' THEN 'ok' ELSE 'NOT OK' END || ' - FR-301 offsets';
-- the mock sends U+65E5 for this directive, as raw UTF-8
SELECT CASE WHEN mi_complete('m', '<<CJK>>', return_error_details => true)::jsonb ->> 'error' LIKE '%database encoding lacks' THEN 'ok' ELSE 'NOT OK' END || ' - FR-301 character that does not exist in LATIN1';
\c postgres
DROP DATABASE mi_latin1;
