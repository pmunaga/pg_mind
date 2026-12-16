-- Settings
\set VERBOSITY terse
\pset format unaligned
\pset tuples_only on
SET search_path = public, t;
SELECT t.is('FR-001 default provider', current_setting('mi.provider'), 'openai');
SET mi.provider = 'ollama';
SELECT t.is('FR-001 SET works', current_setting('mi.provider'), 'ollama');
RESET mi.provider;
SET mi.provider = 'claude';
SELECT t.is('FR-010 claude is an alias of anthropic', current_setting('mi.provider'), 'anthropic');
RESET mi.provider;
SELECT t.is('FR-001 every setting is documented', (SELECT count(*) FROM pg_settings WHERE name LIKE 'mi.%' AND coalesce(short_desc, '') = ''), 0::bigint);
SELECT name, context FROM pg_settings WHERE name LIKE 'mi.%' ORDER BY name COLLATE "C";

-- masking
SELECT t.is('FR-003 key is masked', current_setting('mi.openai_api_key'), '********1234');
SELECT t.ok('FR-003 key is masked in pg_settings', (SELECT setting NOT LIKE '%openai%' FROM pg_settings WHERE name = 'mi.openai_api_key'));
SET mi.openai_api_key = 'short';
SELECT t.is('FR-003 short key is masked completely', current_setting('mi.openai_api_key'), '********');
SET mi.openai_api_key = '';
SELECT t.is('FR-003 empty key shows as empty', current_setting('mi.openai_api_key'), '');
RESET mi.openai_api_key;
SET mi.extra_headers = '{"api-key": "secret"}';
SELECT t.is('FR-003 extra headers are masked', current_setting('mi.extra_headers'), '********');
RESET mi.extra_headers;

-- validation
SELECT t.raises('FR-004 unknown provider', $$SET mi.provider = 'nope'$$, '22023');
SELECT t.raises('FR-004 URL scheme file', $$SET mi.openai_base_url = 'file:///etc/passwd'$$, '22023');
SELECT t.raises('FR-004 URL without scheme', $$SET mi.openai_base_url = 'localhost:8080'$$, '22023');
SELECT t.raises('FR-004 URL with query', $$SET mi.openai_base_url = 'http://x/?a=b'$$, '22023');
SELECT t.raises('FR-004 URL with space', $$SET mi.openai_base_url = 'http://x y'$$, '22023');
SELECT t.raises('FR-004 key with line break', $$SET mi.openai_api_key = E'a\r\nX-Evil: 1'$$, '22023');
SELECT t.raises('FR-004 version with line break', $$SET mi.anthropic_version = E'a\nb'$$, '22023');
SELECT t.raises('FR-004 temperature too high', $$SET mi.temperature = 2.1$$, '22023');
SELECT t.raises('FR-004 negative retries', $$SET mi.max_retries = -1$$, '22023');
SELECT t.raises('FR-004 zero timeout', $$SET mi.timeout_ms = 0$$, '22023');
SELECT t.raises('FR-004 extra_body is an array', $$SET mi.extra_body = '[1]'$$, '22023');
SELECT t.raises('FR-004 on_error', $$SET mi.on_error = 'maybe'$$, '22023');
-- PostgreSQL 14 cannot reserve a prefix, so it accepts unknown mi.* names: not checked there
SELECT CASE WHEN current_setting('server_version_num')::int < 150000 THEN 'ok - FR-004 unknown setting' ELSE t.raises('FR-004 unknown setting', $$SET mi.no_such_setting = 1$$, '42602') END;
SET mi.timeout_ms = '2min';
SELECT t.is('FR-001 units are understood', current_setting('mi.timeout_ms'), '2min');
RESET mi.timeout_ms;

-- keys
SET mi.openai_api_key = '';
SELECT t.raises('FR-005 missing key raises', $$SELECT mi_complete('', 'hi')$$, 'MI001', '%no API key%openai%');
SELECT t.raises('FR-024 missing key raises even with details', $$SELECT mi_complete('', 'hi', return_error_details => true)$$, 'MI001');
RESET mi.openai_api_key;
SELECT mi_complete('gemini::g', 'hi');
SELECT t.is('FR-005 key from the environment', t.last() #>> '{headers,x-goog-api-key}', 'key-from-environment');
SET mi.gemini_api_key = 'key-from-setting';
SELECT mi_complete('gemini::g', 'hi');
SELECT t.is('FR-005 the setting wins over the environment', t.last() #>> '{headers,x-goog-api-key}', 'key-from-setting');
SET mi.openai_compatible_base_url = '';
SELECT t.raises('FR-024 missing base URL raises', $$SELECT mi_complete('openai_compatible::m', 'hi')$$, 'MI001', '%no base URL%');
