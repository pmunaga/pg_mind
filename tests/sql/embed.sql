-- mi_embed, mi_multi_embed and mi_similarity
\set VERBOSITY terse
\pset format unaligned
\pset tuples_only on
SET search_path = public, t;
SELECT t.is('FR-140 text', array_length(mi_embed('e', 'hello world'), 1), 32);
SELECT t.is('FR-140 openai request', t.last() - 'headers', '{"path": "/v1/embeddings", "body": {"model": "e", "input": ["hello world"]}}'::jsonb);
SELECT t.is('FR-140 type', pg_typeof(mi_embed('', 'x'))::text, 'real[]');
SELECT t.is('FR-012 default embedding model', t.last() #>> '{body,model}', 'text-embedding-3-small');
SELECT t.is('FR-140 ollama', array_length(mi_embed('ollama::', 'hello'), 1), 32);
SELECT t.is('FR-140 ollama request', t.last() - 'headers', '{"path": "/api/embed", "body": {"model": "nomic-embed-text", "input": ["hello"]}}'::jsonb);
SELECT t.is('FR-140 gemini', array_length(mi_embed('gemini::e', 'hello'), 1), 32);
SELECT t.is('FR-140 gemini request', t.last() - 'headers', '{"path": "/v1beta/models/e:embedContent", "body": {"content": {"parts": [{"text": "hello"}]}}}'::jsonb);
SELECT t.is('FR-140 image', array_length(mi_embed('openai_compatible::clip', to_file('abc'::bytea, 'image/png')), 1), 32);
SELECT t.is('FR-140 image request', t.last() #> '{body,input}', '[{"image": "data:image/png;base64,YWJj"}]'::jsonb);
SELECT t.is('FR-300 NULL', mi_embed('e', NULL::text), NULL);
SET mi.on_error = 'error';
SELECT t.raises('FR-140 openai takes no image', $$SELECT mi_embed('e', to_file('abc'::bytea, 'image/png'))$$, '0A000', 'embeddings of files of type image/png are not supported by provider "openai"');
SELECT t.raises('FR-140 empty text', $$SELECT mi_embed('e', '')$$, 'MI007');
SELECT t.raises('FR-140 no embedding', $$SELECT mi_embed('e', '<<RAW {"data": []}>>')$$, 'MI004', '%no embedding%');
SELECT t.raises('FR-140 not numbers', $$SELECT mi_embed('e', '<<RAW {"data": [{"embedding": [1, "x"]}]}>>')$$, 'MI004', '%invalid number%');
SELECT t.raises('FR-140 number too large', $$SELECT mi_embed('e', '<<RAW {"data": [{"embedding": [1e300]}]}>>')$$, 'MI004');
RESET mi.on_error;
SELECT mi_embed('e', '<<STATUS 400>>');

SELECT t.is('FR-141 text', jsonb_array_length(mi_multi_embed('e', 'hello') #> '{value,0,embedding}'), 32);
SELECT t.is('FR-141 text has no scope', mi_multi_embed('e', 'hello') #> '{value,0}' ? 'embedding_scope', false);
SELECT t.is('FR-141 audio', (mi_multi_embed('gemini::e', to_file('@docs', 'hello.wav')) #> '{value,0}') - 'embedding', '{"embedding_option": "fused", "embedding_scope": "asset"}'::jsonb);
SELECT t.is('FR-141 options', mi_multi_embed('e', 'hello', '{"embedding_scope": ["asset"], "embedding_type": ["fused_embedding"]}') -> 'error', 'null'::jsonb);
SELECT t.is('FR-141 failures are reported in the result', mi_multi_embed('e', '<<STATUS 400>>'), '{"value": null, "error": "openai returned HTTP 400: mock error 400"}'::jsonb);
SELECT t.is('FR-300 NULL input', mi_multi_embed('e', NULL::text), NULL);
SELECT t.raises('FR-141 clips', $$SELECT mi_multi_embed('e', 'x', '{"embedding_scope": ["clip"]}')$$, '0A000', 'embedding_scope supports only "asset"');
SELECT t.raises('FR-141 unknown option', $$SELECT mi_multi_embed('e', 'x', '{"start_sec": 1}')$$, '22023');
SELECT t.raises('FR-141 option type', $$SELECT mi_multi_embed('e', 'x', '{"embedding_scope": "asset"}')$$, '22023');

SELECT t.ok('FR-180 same text', abs(mi_similarity('red apple', 'red apple') - 1) < 1e-9);
SELECT t.ok('FR-180 related texts are closer', mi_similarity('red apple pie', 'red apple tart') > mi_similarity('red apple pie', 'fast train'));
SELECT t.ok('FR-180 range', mi_similarity('a', 'b') BETWEEN -1 AND 1);
SELECT t.ok('FR-180 opposite vectors', abs(mi_similarity('<<RAW {"data": [{"embedding": [1, 2]}]}>>', '<<RAW {"data": [{"embedding": [-1, -2]}]}>>') + 1) < 1e-9);
SELECT t.ok('FR-180 model option', mi_similarity('a', 'a', '{"model": "ollama::e"}') > 0.99);
SELECT t.is('FR-180 model was used', t.last() ->> 'path', '/api/embed');
SELECT t.ok('FR-180 images', mi_similarity(to_file('abc'::bytea, 'image/png'), to_file('abc'::bytea, 'image/png'), '{"model": "openai_compatible::clip"}') > 0.99);
SELECT t.is('FR-300 NULL first', mi_similarity(NULL, 'a'), NULL);
SELECT t.is('FR-300 NULL second', mi_similarity('a', NULL), NULL);
SET mi.on_error = 'error';
SELECT t.raises('FR-180 dimensions differ', $$SELECT mi_similarity('a', '<<RAW {"data": [{"embedding": [1, 2]}]}>>')$$, 'MI004', '%different dimensions: 32 and 2');
SELECT t.raises('FR-180 zero vector', $$SELECT mi_similarity('a <<ZERO>>', 'b <<ZERO>>')$$, 'MI004', '%all-zero%');
SELECT t.raises('FR-180 unknown option', $$SELECT mi_similarity('a', 'b', '{"metric": "l2"}')$$, '22023');
SELECT t.raises('FR-180 model type', $$SELECT mi_similarity('a', 'b', '{"model": 1}')$$, '22023');
