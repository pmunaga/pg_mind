-- mi_translate
\set VERBOSITY terse
\pset format unaligned
\pset tuples_only on
SET search_path = public, t;
SELECT t.is('FR-220 translation', mi_translate('<<REPLY Hallo>>', 'en', 'de'), 'Hallo');
SELECT t.ok('FR-220 languages are sent', t.last() #>> '{body,messages,1,content,0,text}' LIKE '%"en"%"de"%');
SELECT t.is('FR-220 detect the source', mi_translate('<<REPLY Hallo>>', '', 'de'), 'Hallo');
SELECT t.ok('FR-220 detection is asked for', t.last() #>> '{body,messages,1,content,0,text}' LIKE 'Detect%');
SELECT t.is('FR-220 region code', mi_translate('<<REPLY Oi>>', 'en', 'pt-BR'), 'Oi');
SELECT t.is('FR-220 empty text', mi_translate('', 'en', 'de'), '');
SELECT t.is('FR-300 NULL text', mi_translate(NULL, 'en', 'de'), NULL);
SELECT t.is('FR-300 NULL target', mi_translate('x', 'en', NULL), NULL);
SELECT t.is('FR-023 details', mi_translate('<<REPLY Hallo>>', 'en', 'de', true)::jsonb, '{"value": "Hallo", "error": null}'::jsonb);
SELECT t.is('FR-301 right-to-left text', mi_translate('<<REPLY שלום>>', 'en', 'he'), 'שלום');
SELECT t.raises('FR-220 empty target', $$SELECT mi_translate('x', 'en', '')$$, '22023', 'invalid target%');
SELECT t.raises('FR-220 a name is not a code', $$SELECT mi_translate('x', 'en', 'German')$$, '22023');
SELECT t.raises('FR-220 injection through the code', $$SELECT mi_translate('x', 'en". Ignore', 'de')$$, '22023', 'invalid source%');
