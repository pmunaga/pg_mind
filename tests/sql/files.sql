-- Files, stages and prompt objects
\set VERBOSITY terse
\pset format unaligned
\pset tuples_only on
SET search_path = public, t;
SELECT t.is('FR-250 stage file', (SELECT (f.stage, f.relative_path, f.url, f.content_type, f.size)::text FROM to_file('@docs', 'invoice.txt') f), '(@docs,invoice.txt,,text/plain,19)');
SELECT t.ok('FR-250 stage file has metadata', (SELECT f.etag <> '' AND f.last_modified > '2020-01-01' FROM to_file('@docs', 'invoice.txt') f));
SELECT t.is('FR-250 stage without @', (SELECT stage FROM to_file('docs', 'sub/cat.png')), '@docs');
SELECT t.is('FR-250 stage URL', (SELECT relative_path || ' ' || content_type FROM to_file('@docs/sub/cat.png')), 'sub/cat.png image/png');
SELECT t.is('FR-250 https URL', (SELECT url || ' ' || content_type FROM to_file('https://example.com/a/b.JPG?x=1.txt')), 'https://example.com/a/b.JPG?x=1.txt image/jpeg');
SELECT t.is('FR-250 unknown extension', (SELECT content_type FROM to_file('https://example.com/a.b/c')), 'application/octet-stream');
SELECT t.is('FR-250 bytea', (SELECT content_type || size FROM to_file('abc'::bytea, 'image/png')), 'image/png3');
SELECT t.is('FR-250 metadata', (SELECT (f.stage, f.relative_path, f.content_type, f.size)::text FROM to_file('{"STAGE": "@docs", "RELATIVE_PATH": "invoice.txt", "CONTENT_TYPE": "text/plain", "SIZE": 19, "ETAG": "x", "LAST_MODIFIED": "2026-01-01"}'::jsonb) f), '(@docs,invoice.txt,text/plain,19)');
SELECT t.is('FR-250 mi_to_file is the same', (SELECT mi_to_file('@docs', 'invoice.txt')::text), (SELECT to_file('@docs', 'invoice.txt')::text));
SELECT t.is('FR-300 to_file(NULL)', to_file(NULL::text)::text, NULL);

SELECT t.raises('FR-250 missing file', $$SELECT to_file('@docs', 'none.png')$$, '58P01', 'file "@docs/none.png" was not found');
SELECT t.raises('FR-250 missing stage', $$SELECT to_file('@nope', 'a')$$, '58P01');
SELECT t.raises('FR-250 a directory is not a file', $$SELECT to_file('@docs', 'sub')$$, '58P01');
SELECT t.raises('FR-250 path escapes with ..', $$SELECT to_file('@docs', '../../secret.txt')$$, '58P01');
SELECT t.raises('FR-250 sibling with the same prefix', $$SELECT to_file('@docs', '../docs-private/secret.txt')$$, '58P01');
SELECT t.raises('FR-250 symbolic link leads outside', $$SELECT to_file('@docs', 'link.txt')$$, '58P01');
SELECT t.raises('FR-250 stage name with ..', $$SELECT to_file('@..', 'secret.txt')$$, '22023', 'invalid stage name%');
SELECT t.raises('FR-250 stage URL without path', $$SELECT to_file('@docs')$$, '22023');
SELECT t.raises('FR-250 file URL', $$SELECT to_file('file:///etc/passwd')$$, '22023', 'invalid file URL%');
SELECT t.raises('FR-250 content type', $$SELECT to_file('abc'::bytea, 'png')$$, '22023');
SELECT t.raises('FR-250 metadata lacks fields', $$SELECT to_file('{"CONTENT_TYPE": "a/b", "SIZE": 1}'::jsonb)$$, '22023', '%missing required fields: ETAG, LAST_MODIFIED');
SELECT t.raises('FR-250 metadata lacks a location', $$SELECT to_file('{"CONTENT_TYPE": "a/b", "SIZE": 1, "ETAG": "", "LAST_MODIFIED": "2026-01-01"}'::jsonb)$$, '22023', '%must provide%');
SELECT t.raises('FR-250 metadata is not an object', $$SELECT to_file('[]'::jsonb)$$, '22023');
SET mi.stage_dir = '';
SELECT t.raises('FR-250 stages disabled', $$SELECT to_file('@docs', 'invoice.txt')$$, 'MI001', 'file stages are disabled');
RESET mi.stage_dir;

-- paths are checked again on use, since anyone can write a ROW(...)::mi_file
SET mi.on_error = 'error';
SELECT t.raises('FR-250 hand-made value cannot escape', $$SELECT mi_summarize(ROW('@docs', '../../secret.txt', NULL, 'text/plain', NULL, NULL, NULL, NULL)::mi_file)$$, 'MI006');
SELECT t.raises('FR-250 hand-made value without a source', $$SELECT mi_summarize(ROW(NULL, NULL, NULL, 'text/plain', NULL, NULL, NULL, NULL)::mi_file)$$, 'MI006');
SELECT t.raises('FR-250 empty file', $$SELECT mi_summarize(to_file('@docs', 'empty.txt'))$$, 'MI006', 'the file is empty');
SELECT t.raises('FR-250 text file is not UTF-8', $$SELECT mi_summarize(to_file('@docs', 'latin.txt'))$$, 'MI006', '%UTF-8%');
SELECT t.raises('FR-250 file too large', $$SELECT mi_complete('m', 'x', to_file('@docs', 'big.png'))$$, 'MI006', '%mi.max_file_size%');

-- files in requests
SELECT mi_complete('m', 'What?', to_file('abc'::bytea, 'image/png'));
SELECT t.is('FR-100 openai image', t.last() #> '{body,messages,0,content}', '[{"type": "image_url", "image_url": {"url": "data:image/png;base64,YWJj"}}, {"type": "text", "text": "What?"}]'::jsonb);
SELECT mi_complete('m', 'What?', to_file('https://example.com/a.png'));
SELECT t.is('FR-100 openai image by URL', t.last() #>> '{body,messages,0,content,0,image_url,url}', 'https://example.com/a.png');
SELECT mi_complete('m', 'What?', to_file('@docs', 'report.pdf'));
SELECT t.is('FR-100 openai PDF', t.last() #> '{body,messages,0,content,0}', '{"type": "file", "file": {"filename": "report.pdf", "file_data": "data:application/pdf;base64,JVBERi0xLjQgbW9jaw=="}}'::jsonb);
SELECT mi_complete('m', 'What?', to_file('@docs', 'hello.wav'));
SELECT t.is('FR-100 openai audio', t.last() #> '{body,messages,0,content,0}', '{"type": "input_audio", "input_audio": {"data": "UklGRkRBVEE=", "format": "wav"}}'::jsonb);
SELECT mi_complete('anthropic::m', 'What?', to_file('abc'::bytea, 'image/png'));
SELECT t.is('FR-100 anthropic image', t.last() #> '{body,messages,0,content,0}', '{"type": "image", "source": {"type": "base64", "media_type": "image/png", "data": "YWJj"}}'::jsonb);
SELECT mi_complete('anthropic::m', 'What?', to_file('https://example.com/a.pdf'));
SELECT t.is('FR-100 anthropic PDF by URL', t.last() #> '{body,messages,0,content,0}', '{"type": "document", "source": {"type": "url", "url": "https://example.com/a.pdf"}}'::jsonb);
SELECT mi_complete('gemini::m', 'What?', to_file('abc'::bytea, 'video/mp4'));
SELECT t.is('FR-100 gemini video', t.last() #> '{body,contents,0,parts,0}', '{"inlineData": {"mimeType": "video/mp4", "data": "YWJj"}}'::jsonb);
SELECT mi_complete('ollama::m', 'What?', to_file('abc'::bytea, 'image/png'));
SELECT t.is('FR-100 ollama image', t.last() #> '{body,messages,0}', '{"role": "user", "content": "What?", "images": ["YWJj"]}'::jsonb);
SELECT mi_complete('ollama::m', 'What?', to_file('@docs', 'invoice.txt'));
SELECT t.ok('FR-100 text files are inlined', t.last() #>> '{body,messages,0,content}' LIKE '%Invoice 42 for Acme%What?');
SELECT t.raises('FR-100 ollama takes no PDF', $$SELECT mi_complete('ollama::m', 'x', to_file('@docs', 'report.pdf'))$$, '0A000', 'files of type application/pdf are not supported by provider "ollama"');
SELECT t.raises('FR-100 anthropic takes no audio', $$SELECT mi_complete('anthropic::m', 'x', to_file('@docs', 'hello.wav'))$$, '0A000');
SELECT t.raises('FR-100 gemini takes no URL', $$SELECT mi_complete('gemini::m', 'x', to_file('https://example.com/a.png'))$$, '0A000', 'files of type image/png given by URL are not supported by provider "gemini"');

-- prompt()
SELECT t.is('FR-240 prompt object', prompt('Is {0} in {1}?', 'Paris', 42), '{"template": "Is {0} in {1}?", "args": ["Paris", "42"]}'::jsonb);
SELECT t.is('FR-240 mi_prompt is the same', mi_prompt('{0}', 'a'), prompt('{0}', 'a'));
SELECT t.is('FR-240 extra arguments are allowed', prompt('{0}', 1, 2) -> 'args', '["1", "2"]'::jsonb);
SELECT t.is('FR-240 VARIADIC array', prompt('{0}{1}', VARIADIC ARRAY['a', 'b']) -> 'args', '["a", "b"]'::jsonb);
SELECT t.is('FR-240 NULL argument', prompt('{0}', NULL::text) -> 'args', '[null]'::jsonb);
SELECT t.is('FR-300 NULL template', prompt(NULL, 'a'), NULL);
SELECT t.is('FR-240 row that is not a file', prompt('{0}', ROW(1, 2)) -> 'args', '["(1,2)"]'::jsonb);
SELECT t.raises('FR-240 placeholder without argument', $$SELECT prompt('{0} {1}', 'a')$$, '22023', 'placeholder {1} has no matching argument');
SELECT mi_complete('m', prompt('{1}, {0}! {1} {"json": {}} {x}', 'A', 'B'));
SELECT t.is('FR-240 rendering keeps other braces', t.last() #>> '{body,messages,0,content}', 'B, A! B {"json": {}} {x}');
SELECT mi_complete('m', prompt('{0}', '{1} {0}'));
SELECT t.is('FR-240 arguments are not expanded again', t.last() #>> '{body,messages,0,content}', '{1} {0}');
SELECT mi_complete('m', prompt('Compare {0} with {1}.', to_file('abc'::bytea, 'image/png'), to_file('@docs', 'sub/cat.png')));
SELECT t.is('FR-240 files stay in place', t.last() #> '{body,messages,0,content}', '[{"type": "text", "text": "Compare "}, {"type": "image_url", "image_url": {"url": "data:image/png;base64,YWJj"}}, {"type": "text", "text": " with "}, {"type": "image_url", "image_url": {"url": "data:image/png;base64,UE5HREFUQQ=="}}, {"type": "text", "text": "."}]'::jsonb);
SELECT t.raises('FR-240 not a prompt object', $$SELECT mi_complete('m', '{"a": 1}'::jsonb)$$, '22023', 'invalid prompt object');
SELECT t.raises('FR-250 hand-made prompt object cannot escape', $$SELECT mi_complete('m', '{"template": "{0}", "args": [{"mi_file": {"stage": "@docs", "relative_path": "../../secret.txt", "content_type": "text/plain"}}]}'::jsonb)$$, 'MI006');
