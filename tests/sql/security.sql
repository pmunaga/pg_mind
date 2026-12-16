-- Privileges
\set VERBOSITY terse
\pset format unaligned
\pset tuples_only on
SET search_path = public, t;
SELECT t.is('FR-302 nothing is executable by PUBLIC', (SELECT count(*) FROM pg_proc p JOIN pg_depend d ON d.objid = p.oid AND d.classid = 'pg_proc'::regclass AND d.deptype = 'e' JOIN pg_extension e ON e.oid = d.refobjid AND e.extname = 'pg_mind' WHERE has_function_privilege('public', p.oid, 'EXECUTE')), 0::bigint);
CREATE ROLE mi_tester;
GRANT USAGE ON SCHEMA t TO mi_tester;
SET ROLE mi_tester;
SELECT t.raises('FR-302 denied before the grant', $$SELECT mi_complete('m', 'x')$$, '42501');
SELECT t.raises('FR-302 users cannot grant themselves access', $$SELECT mi_grant_usage('mi_tester')$$, '42501');
RESET ROLE;
SELECT mi_grant_usage('mi_tester');
SET ROLE mi_tester;
SELECT t.is('FR-302 allowed after the grant', mi_complete('m', '<<REPLY hi>>'), 'hi');
SELECT t.is('FR-302 SQL wrappers are included', mi_classify('a', ARRAY['a', 'b']) ->> 'labels', '["a"]');
SELECT t.is('FR-302 aggregates are included', mi_agg('x', '<<REPLY hi>>'), 'hi');
SELECT t.raises('FR-302 but not the right to grant', $$SELECT mi_grant_usage('mi_tester')$$, '42501');
SELECT t.raises('FR-002 user cannot change the base URL', $$SET mi.openai_base_url = 'http://evil.example'$$, '42501');
SELECT t.raises('FR-002 user cannot change the key', $$SET mi.openai_api_key = 'x'$$, '42501');
SELECT t.raises('FR-002 user cannot change headers', $$SET mi.extra_headers = '{}'$$, '42501');
SELECT t.raises('FR-002 user cannot turn off TLS checks', $$SET mi.verify_tls = off$$, '42501');
SELECT t.raises('FR-002 user cannot change the stage directory', $$SET mi.stage_dir = '/'$$, '42501');
SELECT t.raises('FR-003 user cannot read the key', $$SHOW mi.openai_api_key$$, '42501');
SELECT t.is('FR-003 the key is not in pg_settings', (SELECT count(*) FROM pg_settings WHERE name = 'mi.openai_api_key'), 0::bigint);
SET mi.provider = 'ollama';
SET mi.model = 'x';
SELECT t.is('FR-002 user can choose provider and model', mi_complete('', '<<REPLY hi>>'), 'hi');
RESET mi.provider;
RESET mi.model;
RESET ROLE;
SELECT mi_revoke_usage('mi_tester');
SELECT t.is('FR-302 revoked', has_function_privilege('mi_tester', 'mi_complete(text, jsonb, jsonb, jsonb, boolean, boolean)', 'EXECUTE'), false);
DROP OWNED BY mi_tester;
DROP ROLE mi_tester;
-- the extension works from another schema, and can be dropped
DROP EXTENSION pg_mind;
CREATE SCHEMA ai;
CREATE EXTENSION pg_mind SCHEMA ai;
SELECT t.is('FR-302 other schema', ai.mi_classify('a', ARRAY['a', 'b']) ->> 'labels', '["a"]');
SELECT ai.mi_grant_usage('pg_monitor');
SELECT ai.mi_revoke_usage('pg_monitor');
DROP EXTENSION pg_mind;
