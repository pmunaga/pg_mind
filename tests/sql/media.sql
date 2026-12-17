-- mi_transcribe and mi_parse_document
\set VERBOSITY terse
\pset format unaligned
\pset tuples_only on
SET search_path = public, t;
SELECT t.is('FR-190 whole file', mi_transcribe(to_file('@docs', 'hello.wav')), '{"audio_duration": 3.2, "text": "Hello world"}'::jsonb);
SELECT t.is('FR-190 request', t.last() #> '{body}', '{"model": "whisper-1", "response_format": "verbose_json", "file": "RIFFDATA", "filename": "hello.wav", "file_type": "audio/wav"}'::jsonb);
SELECT t.is('FR-190 words', mi_transcribe(to_file('@docs', 'hello.wav'), '{"timestamp_granularity": "word"}') -> 'segments', '[{"start": 0, "end": 0.5, "text": "Hello"}, {"start": 0.5, "end": 1.1, "text": "world"}]'::jsonb);
SELECT t.is('FR-190 speakers', (SELECT string_agg(s ->> 'speaker_label', ',') FROM jsonb_array_elements(mi_transcribe(to_file('@docs', 'hello.wav'), '{"timestamp_granularity": "speaker"}') -> 'segments') s), 'SPEAKER_00,SPEAKER_01,SPEAKER_00');
SELECT t.is('FR-190 speakers need another model', t.last() #>> '{body,model}', 'gpt-4o-transcribe-diarize');
SET mi.transcription_model = 'gpt-4o-transcribe';
SELECT t.is('FR-190 unknown duration', mi_transcribe(to_file('RIFF'::bytea, 'audio/mpeg')), '{"audio_duration": null, "text": "Hello world"}'::jsonb);
SELECT t.is('FR-190 inline content gets a file name', t.last() #>> '{body,filename}', 'file.mp3');
SET mi.transcription_model = 'gemini::g';
SELECT t.is('FR-190 gemini', mi_transcribe(to_file('@docs', 'hello.wav')), '{"audio_duration": 2.5, "text": "Hello from Gemini"}'::jsonb);
SELECT t.is('FR-190 gemini speakers', mi_transcribe(to_file('@docs', 'hello.wav'), '{"timestamp_granularity": "speaker"}') #>> '{segments,1,speaker_label}', 'SPEAKER_01');
SELECT t.is('FR-190 gemini words', mi_transcribe(to_file('@docs', 'hello.wav'), '{"timestamp_granularity": "word"}') #> '{segments,0}', '{"start": 0, "end": 1, "text": "Hello"}'::jsonb);
SET mi.transcription_model = 'ollama::x';
SELECT t.raises('FR-190 provider without transcription', $$SELECT mi_transcribe(to_file('@docs', 'hello.wav'))$$, '0A000', 'mi_transcribe is not supported by provider "ollama"');
RESET mi.transcription_model;
SELECT t.is('FR-300 NULL', mi_transcribe(NULL), NULL);
SELECT t.is('FR-190 not audio', mi_transcribe(to_file('@docs', 'report.pdf'), return_error_details => true) ->> 'error', 'files of type application/pdf cannot be transcribed');
SELECT t.is('FR-190 URL', mi_transcribe(to_file('https://example.com/a.mp3'), return_error_details => true) ->> 'error', 'a file given by URL cannot be used here');
SELECT t.is('FR-190 failure', mi_transcribe(to_file('<<STATUS 400>>'::bytea, 'audio/wav'), return_error_details => true), '{"value": null, "error": "openai returned HTTP 400: mock error 400"}'::jsonb);
SELECT t.is('FR-190 no transcript', mi_transcribe(to_file('<<RAW {}>>'::bytea, 'audio/wav'), return_error_details => true) ->> 'error', 'the response contains no transcript');
SELECT t.raises('FR-190 granularity', $$SELECT mi_transcribe(to_file('@docs', 'hello.wav'), '{"timestamp_granularity": "letter"}')$$, '22023');
SELECT t.raises('FR-190 unknown option', $$SELECT mi_transcribe(to_file('@docs', 'hello.wav'), '{"language": "en"}')$$, '22023');

SELECT t.is('FR-200 PDF', mi_parse_document(to_file('@docs', 'report.pdf')), '{"metadata": {"pageCount": 3}, "content": "# Page 0\n\n# Page 1\n\n# Page 2"}'::jsonb);
SELECT t.ok('FR-200 OCR asks for plain text', t.last() #>> '{body,messages,1,content,1,text}' LIKE '%plain text%');
SELECT t.is('FR-200 page split', mi_parse_document(to_file('@docs', 'report.pdf'), '{"mode": "LAYOUT", "page_split": true}') #> '{pages,2}', '{"index": 2, "content": "# Page 2"}'::jsonb);
SELECT t.ok('FR-200 LAYOUT asks for Markdown', t.last() #>> '{body,messages,1,content,1,text}' LIKE '%Markdown%');
SELECT t.is('FR-200 AGENTIC', mi_parse_document(to_file('@docs', 'report.pdf'), '{"mode": "agentic"}') #>> '{metadata,pageCount}', '3');
SELECT t.ok('FR-200 AGENTIC asks for figures', t.last() #>> '{body,messages,1,content,1,text}' LIKE '%figure%');
SELECT t.is('FR-200 page filter', mi_parse_document(to_file('@docs', 'report.pdf'), '{"page_filter": [{"start": 0, "end": 1}, {"start": 2, "end": 9}]}'), '{"metadata": {"pageCount": 3, "processedPageCount": 2}, "pages": [{"index": 0, "content": "# Page 0"}, {"index": 2, "content": "# Page 2"}]}'::jsonb);
SELECT t.is('FR-200 filter selects nothing', mi_parse_document(to_file('@docs', 'report.pdf'), '{"page_filter": [{"start": 7, "end": 9}]}', true) ->> 'error', 'page_filter selects no page of the document');
SELECT t.mark();
SELECT t.is('FR-200 text file', mi_parse_document(to_file('@docs', 'invoice.txt')), '{"metadata": {"pageCount": 1}, "content": "Invoice 42 for Acme"}'::jsonb);
SELECT t.is('FR-200 text file, split', mi_parse_document(to_file('@docs', 'invoice.txt'), '{"page_split": true}') -> 'pages', '[{"index": 0, "content": "Invoice 42 for Acme"}]'::jsonb);
SELECT t.is('FR-200 text files need no model', t.count(), 0::bigint);
SELECT t.is('FR-300 NULL document', mi_parse_document(NULL), NULL);
SELECT t.is('FR-023 details', mi_parse_document(to_file('@docs', 'invoice.txt'), return_error_details => true) -> 'error', 'null'::jsonb);
SELECT t.is('FR-200 unsupported type', mi_parse_document(to_file('abc'::bytea, 'application/msword'), return_error_details => true) ->> 'error', 'files of type application/msword are not supported by provider "openai"');
SELECT t.raises('FR-200 mode', $$SELECT mi_parse_document(to_file('@docs', 'report.pdf'), '{"mode": "FAST"}')$$, '22023');
SELECT t.raises('FR-200 images', $$SELECT mi_parse_document(to_file('@docs', 'report.pdf'), '{"extract_images": true}')$$, '0A000');
SELECT t.raises('FR-200 page_split type', $$SELECT mi_parse_document(to_file('@docs', 'report.pdf'), '{"page_split": "yes"}')$$, '22023');
SELECT t.raises('FR-200 reversed range', $$SELECT mi_parse_document(to_file('@docs', 'report.pdf'), '{"page_filter": [{"start": 2, "end": 2}]}')$$, '22023');
SELECT t.raises('FR-200 empty filter', $$SELECT mi_parse_document(to_file('@docs', 'report.pdf'), '{"page_filter": []}')$$, '22023');
