-- Install the extension and the assertion helpers used by every other file
\set VERBOSITY terse
\pset format unaligned
\pset tuples_only on
-- an installation of the first release can be updated
CREATE EXTENSION pg_mind VERSION '1.0.0';
ALTER EXTENSION pg_mind UPDATE;
SELECT extversion FROM pg_extension WHERE extname = 'pg_mind';
DROP EXTENSION pg_mind;
-- and so can one of 1.1.0
CREATE EXTENSION pg_mind VERSION '1.1.0';
ALTER EXTENSION pg_mind UPDATE;
SELECT extversion FROM pg_extension WHERE extname = 'pg_mind';
DROP EXTENSION pg_mind;
CREATE EXTENSION pg_mind;
CREATE SCHEMA t;
-- is: equality, treating NULLs as equal
CREATE FUNCTION t.is(name text, got anyelement, want anyelement) RETURNS text LANGUAGE sql AS $$
    SELECT CASE WHEN got IS NOT DISTINCT FROM want THEN 'ok - ' || name
           ELSE format('NOT OK - %s: got %s, want %s', name, coalesce(got::text, 'NULL'), coalesce(want::text, 'NULL')) END $$;
CREATE FUNCTION t.ok(name text, cond boolean) RETURNS text LANGUAGE sql AS $$
    SELECT CASE WHEN cond THEN 'ok - ' ELSE 'NOT OK - ' END || name $$;
-- raises: the statement must fail with this SQLSTATE and a matching message
CREATE FUNCTION t.raises(name text, stmt text, state text, pattern text DEFAULT '%') RETURNS text LANGUAGE plpgsql AS $$
BEGIN
    EXECUTE stmt;
    RETURN format('NOT OK - %s: no error', name);
EXCEPTION WHEN query_canceled OR OTHERS THEN
    IF SQLSTATE = state AND SQLERRM LIKE pattern THEN
        RETURN 'ok - ' || name;
    END IF;
    RETURN format('NOT OK - %s: got %s %s', name, SQLSTATE, SQLERRM);
END $$;
-- The mock LLM writes each request to a file, one JSON object per line
CREATE FUNCTION t.requests() RETURNS SETOF jsonb LANGUAGE sql VOLATILE AS $$
    SELECT l::jsonb FROM regexp_split_to_table(pg_read_file(current_setting('mitest.capture')), E'\n')
        WITH ORDINALITY r(l, n) WHERE l <> '' ORDER BY n $$;
CREATE FUNCTION t.mark() RETURNS void LANGUAGE plpgsql AS $$
BEGIN PERFORM set_config('mitest.mark', (SELECT count(*) FROM t.requests())::text, false); END $$;
CREATE FUNCTION t.count() RETURNS bigint LANGUAGE sql VOLATILE AS $$
    SELECT (SELECT count(*) FROM t.requests()) - current_setting('mitest.mark')::bigint $$;
CREATE FUNCTION t.last() RETURNS jsonb LANGUAGE sql VOLATILE AS $$
    SELECT r FROM t.requests() WITH ORDINALITY q(r, n) ORDER BY n DESC LIMIT 1 $$;
SELECT t.is('version', mi_version(), '1.1.1');
SELECT t.is('version matches the control file', mi_version(), (SELECT extversion FROM pg_extension WHERE extname = 'pg_mind'));
