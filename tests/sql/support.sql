-- What each provider can do (FR-028). mi.on_error keeps its default throughout, under which an
-- ordinary failure gives NULL: an unsupported feature must raise all the same.
\set VERBOSITY terse
\pset format unaligned
\pset tuples_only on
SET search_path = public, t;
SET client_min_messages = error;

CREATE TABLE t.f (n int, name text, call text);
INSERT INTO t.f VALUES
    (1, 'mi_complete', $$mi_complete('', 'Hi')$$),
    (2, 'mi_classify', $$mi_classify('I like food', ARRAY['food', 'sport'])$$),
    (3, 'mi_filter', $$mi_filter('Paris is in France')$$),
    (4, 'mi_extract', $$mi_extract('Ann lives here', '{"who": "Who?"}'::jsonb) -> 'response' ->> 'who'$$),
    (5, 'mi_sentiment', $$mi_sentiment('I love it')$$),
    (6, 'mi_summarize', $$mi_summarize(repeat('A long text. ', 30))$$),
    (7, 'mi_translate', $$mi_translate('Hallo', 'de', 'en')$$),
    (8, 'mi_redact', $$mi_redact('Hello')$$),
    (9, 'mi_agg', $$(SELECT mi_agg(x, 'Count') FROM (VALUES ('a'), ('b')) v(x))$$),
    (10, 'mi_summarize_agg', $$(SELECT mi_summarize_agg(x) FROM (VALUES ('a'), ('b')) v(x))$$),
    (11, 'mi_embed', $$mi_embed('', 'a')$$),
    (12, 'mi_multi_embed', $$mi_multi_embed('', 'a') #> '{value,0,embedding}'$$),
    (13, 'mi_similarity', $$mi_similarity('a', 'a')$$),
    (14, 'mi_transcribe', $$mi_transcribe(to_file('@docs', 'hello.wav'))$$),
    (15, 'mi_parse_document, PDF', $$mi_parse_document(to_file('@docs', 'report.pdf'))$$),
    (16, 'mi_parse_document, image', $$mi_parse_document(to_file('@docs', 'sub/cat.png'))$$),
    (17, 'mi_parse_document, text', $$mi_parse_document(to_file('@docs', 'invoice.txt'))$$),
    (18, 'mi_complete, PDF', $$mi_complete('', 'What?', to_file('@docs', 'report.pdf'))$$),
    (19, 'mi_complete, image', $$mi_complete('', 'What?', to_file('@docs', 'sub/cat.png'))$$),
    (20, 'mi_complete, audio', $$mi_complete('', 'What?', to_file('@docs', 'hello.wav'))$$),
    (21, 'mi_classify, PDF', $$mi_classify(to_file('@docs', 'report.pdf'), ARRAY['food', 'sport'])$$),
    (22, 'mi_filter, PDF', $$mi_filter('Is it long?', to_file('@docs', 'report.pdf'))$$),
    (23, 'mi_extract, PDF', $$mi_extract(to_file('@docs', 'report.pdf'), '{"schema": {"type": "object", "properties": {"a": {"type": "string"}}}}'::jsonb)$$),
    (24, 'mi_summarize, PDF', $$mi_summarize(to_file('@docs', 'report.pdf'))$$),
    (25, 'mi_embed, image', $$mi_embed('', to_file('@docs', 'sub/cat.png'))$$),
    (26, 'mi_multi_embed, image', $$mi_multi_embed('', to_file('@docs', 'sub/cat.png')) #> '{value,0,embedding}'$$),
    (27, 'mi_similarity, images', $$mi_similarity(to_file('@docs', 'sub/cat.png'), to_file('@docs', 'sub/cat.png'))$$);

-- yes: a result. no: 0A000 without any request. Anything else is shown as it is.
CREATE FUNCTION t.outcome(call text) RETURNS text LANGUAGE plpgsql AS $$
DECLARE
    got text;
BEGIN
    PERFORM t.mark();
    BEGIN
        EXECUTE 'SELECT (' || call || ')::text' INTO got;
        RETURN CASE WHEN got IS NULL THEN 'NULL' ELSE 'yes' END;
    EXCEPTION WHEN OTHERS THEN
        RETURN CASE WHEN t.count() > 0 THEN 'sent a request: ' || SQLERRM
                    WHEN SQLSTATE = '0A000' THEN 'no' ELSE SQLSTATE END;
    END;
END $$;
CREATE FUNCTION t.row(call text) RETURNS text LANGUAGE plpgsql AS $$
DECLARE
    p text;
    res text := '';
BEGIN
    FOREACH p IN ARRAY ARRAY['openai', 'anthropic', 'gemini', 'ollama', 'llamafile', 'openai_compatible'] LOOP
        PERFORM set_config('mi.provider', p, true);
        res := res || ' ' || t.outcome(call);
    END LOOP;
    RETURN ltrim(res);
END $$;

-- openai_compatible has no default models, hence MI001
\echo columns: openai anthropic gemini ollama llamafile openai_compatible
CREATE TABLE want (name text, outcome text);
INSERT INTO want SELECT name, 'yes yes yes yes yes MI001' FROM t.f WHERE n <= 10 OR n IN (16, 19);
INSERT INTO want VALUES
    ('mi_embed', 'yes no yes yes yes MI001'),
    ('mi_multi_embed', 'yes no yes yes yes MI001'),
    ('mi_similarity', 'yes no yes yes yes MI001'),
    ('mi_transcribe', 'yes no yes no no MI001'),
    ('mi_parse_document, text', 'yes yes yes yes yes yes'),
    ('mi_complete, audio', 'yes no yes no yes MI001'),
    ('mi_embed, image', 'no no yes no no MI001'),
    ('mi_multi_embed, image', 'no no yes no no MI001'),
    ('mi_similarity, images', 'no no yes no no MI001');
INSERT INTO want SELECT name, 'yes yes yes no no MI001' FROM t.f WHERE name LIKE '%, PDF';
SELECT t.is('FR-028 every case has an expectation', (SELECT count(*) FROM want), (SELECT count(*) FROM t.f));
SELECT t.is('FR-028 ' || name, t.row(call), outcome) FROM t.f JOIN want USING (name) ORDER BY n;

-- with models set, a compatible server gets every request
SET mi.provider = 'openai_compatible';
SET mi.model = 'm';
SET mi.embedding_model = 'e';
SET mi.transcription_model = 'w';
SELECT t.is('FR-028 openai_compatible, ' || name, t.outcome(call), 'yes') FROM t.f ORDER BY n;
RESET ALL;
SET search_path = public, t;

-- naming a model does not give a provider an endpoint it lacks
SELECT t.raises('FR-028 anthropic with a model name', $$SELECT mi_embed('anthropic::some-model', 'a')$$, '0A000', 'mi_embed is not supported by provider "anthropic"');
SET mi.provider = 'claude';
SET mi.embedding_model = 'text-embedding-3-small';
SELECT t.raises('FR-028 plain model name of another provider', $$SELECT mi_similarity('a', 'b')$$, '0A000', 'mi_similarity is not supported by provider "anthropic"');
\set VERBOSITY default
SELECT mi_multi_embed('', 'a');
SELECT mi_transcribe(to_file('@docs', 'hello.wav'));
SELECT mi_parse_document(to_file('@docs', 'report.pdf')) FROM (SELECT set_config('mi.provider', 'ollama', false)) s;
SELECT mi_embed('', to_file('@docs', 'sub/cat.png')) FROM (SELECT set_config('mi.embedding_model', 'openai::e', false)) s;
\set VERBOSITY terse
SET mi.embedding_model = 'openai::e';
SELECT t.is('FR-028 the hint works: another provider for embeddings', array_length(mi_embed('', 'a'), 1), 32);
RESET mi.embedding_model;
SET mi.provider = 'llamafile';
SET mi.transcription_model = 'whisper';
SELECT t.is('FR-028 a llamafile that can transcribe', mi_transcribe(to_file('@docs', 'hello.wav')) ->> 'text', 'Hello world');
RESET mi.transcription_model;
RESET mi.provider;

-- details instead of an error, also for a table of mixed files
SELECT t.is('FR-028 details do not raise', mi_complete('ollama::m', 'x', to_file('@docs', 'report.pdf'), return_error_details => true)::jsonb, '{"value": null, "error": "files of type application/pdf are not supported by provider \"ollama\""}'::jsonb);
SET mi.on_error = 'error';
SELECT t.ok('FR-028 details win over on_error', mi_complete('ollama::m', 'x', to_file('@docs', 'report.pdf'), return_error_details => true) LIKE '%not supported%');
RESET mi.on_error;
SELECT t.is('FR-028 mixed files with details', (SELECT array_agg(mi_parse_document(to_file('@docs', n), return_error_details => true) ->> 'error' IS NULL ORDER BY n) FROM (VALUES ('invoice.txt'), ('report.pdf'), ('sub/cat.png'), ('hello.wav')) v(n)), ARRAY[true, true, true, true]);
SET mi.provider = 'ollama';
SELECT t.is('FR-028 mixed files, one provider cannot read all', (SELECT array_agg(mi_parse_document(to_file('@docs', n), return_error_details => true) ->> 'error' IS NULL ORDER BY n) FROM (VALUES ('invoice.txt'), ('report.pdf'), ('sub/cat.png')) v(n)), ARRAY[true, false, true]);
RESET mi.provider;

-- the server says that it cannot
SELECT t.mark();
SELECT t.raises('FR-028 HTTP 501', $$SELECT mi_complete('m', '<<STATUS 501>>')$$, '0A000', 'openai does not support this request (HTTP 501): mock error 501');
SELECT t.is('FR-020 HTTP 501 is not retried', t.count(), 1::bigint);
CREATE TABLE said (status int, message text);
INSERT INTO said VALUES
    (501, 'This server does not support embeddings. Start it with `--embeddings`'),
    (400, 'Pooling type ''none'' is not OAI compatible. Please use a different pooling type'),
    (400, 'unsupported content[].type'),
    (500, 'image input is not supported - hint: if this is unexpected, you may need to provide the mmproj'),
    (500, 'Audio input is not supported'),
    (500, 'this model is missing data required for image input'),
    (400, 'Invalid content type. image_url is only supported by certain models.'),
    (400, 'Image input modality is not enabled for models/x'),
    (400, 'x is not a multimodal model'),
    (400, 'The model does not support Embeddings API');
SELECT t.raises('FR-028 "' || message || '"', format('SELECT mi_embed(%L, %L)', 'llamafile::', '<<STATUS ' || status || ' ' || message || '>>'), '0A000', 'llamafile does not support this request (HTTP ' || status || '): ' || message) FROM said;
-- similar words about one row's data are ordinary failures
SELECT t.is('FR-028 not matched: ' || message, mi_complete('m', '<<STATUS 400 ' || message || '>>'), NULL)
FROM (VALUES ('Unsupported image format'), ('Invalid image data'), ('Unsupported parameter: temperature'), ('This language is not supported')) v(message);
SELECT t.is('FR-028 a successful answer may say so', mi_complete('m', '<<REPLY It does not support embeddings>>'), 'It does not support embeddings');
SELECT t.ok('FR-028 server reply as details', mi_complete('m', '<<STATUS 501>>', return_error_details => true)::jsonb ->> 'error' LIKE 'openai does not support%');
SELECT t.raises('FR-028 mi_extract has no details option', $$SELECT mi_extract('<<STATUS 501>>', '{"a": "b"}'::jsonb)$$, '0A000');
SELECT t.raises('FR-028 aggregates', $$SELECT mi_agg('<<STATUS 501>>', 'Count')$$, '0A000');
\set VERBOSITY default
SELECT mi_embed('llamafile::', '<<STATUS 400 Pooling type ''none'' is not OAI compatible>>');
SELECT mi_complete('m', '<<STATUS 501>>');
DROP TABLE t.f, want, said;
