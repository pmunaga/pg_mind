/* pg_mind 1.0.0 */
\echo Use "CREATE EXTENSION pg_mind" to load this file. \quit

/*
 * All functions that call a provider are VOLATILE (a model may answer
 * differently each time) and have a high COST, so that the planner evaluates
 * ordinary conditions first.
 */

-- Files and prompts ---------------------------------------------------------

CREATE TYPE mi_file AS (
    stage         text,
    relative_path text,
    url           text,
    content_type  text,
    size          bigint,
    etag          text,
    last_modified timestamptz,
    content       bytea
);
COMMENT ON TYPE mi_file IS 'reference to a file on a stage, at a URL, or held inline';

CREATE FUNCTION to_file(stage_name text, relative_path text) RETURNS mi_file
    AS 'MODULE_PATHNAME', 'to_file_stage' LANGUAGE C STABLE STRICT PARALLEL SAFE;
CREATE FUNCTION to_file(file_url text) RETURNS mi_file
    AS 'MODULE_PATHNAME', 'to_file_url' LANGUAGE C STABLE STRICT PARALLEL SAFE;
CREATE FUNCTION to_file(metadata jsonb) RETURNS mi_file
    AS 'MODULE_PATHNAME', 'to_file_metadata' LANGUAGE C STABLE STRICT PARALLEL SAFE;
CREATE FUNCTION to_file(content bytea, content_type text) RETURNS mi_file
    AS 'MODULE_PATHNAME', 'to_file_bytea' LANGUAGE C IMMUTABLE STRICT PARALLEL SAFE;

CREATE FUNCTION prompt(template text, VARIADIC args "any") RETURNS jsonb
    AS 'MODULE_PATHNAME', 'mi_prompt' LANGUAGE C STABLE PARALLEL SAFE;

-- The same helpers under the mi_ prefix
CREATE FUNCTION mi_to_file(stage_name text, relative_path text) RETURNS mi_file
    AS 'MODULE_PATHNAME', 'to_file_stage' LANGUAGE C STABLE STRICT PARALLEL SAFE;
CREATE FUNCTION mi_to_file(file_url text) RETURNS mi_file
    AS 'MODULE_PATHNAME', 'to_file_url' LANGUAGE C STABLE STRICT PARALLEL SAFE;
CREATE FUNCTION mi_to_file(metadata jsonb) RETURNS mi_file
    AS 'MODULE_PATHNAME', 'to_file_metadata' LANGUAGE C STABLE STRICT PARALLEL SAFE;
CREATE FUNCTION mi_to_file(content bytea, content_type text) RETURNS mi_file
    AS 'MODULE_PATHNAME', 'to_file_bytea' LANGUAGE C IMMUTABLE STRICT PARALLEL SAFE;
CREATE FUNCTION mi_prompt(template text, VARIADIC args "any") RETURNS jsonb
    AS 'MODULE_PATHNAME', 'mi_prompt' LANGUAGE C STABLE PARALLEL SAFE;

-- mi_complete ---------------------------------------------------------------

CREATE FUNCTION mi_complete(
    model text, prompt text,
    model_parameters jsonb DEFAULT NULL,
    response_format jsonb DEFAULT NULL,
    show_details boolean DEFAULT false,
    return_error_details boolean DEFAULT false
) RETURNS text
    AS 'MODULE_PATHNAME', 'mi_complete_text' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;
CREATE FUNCTION mi_complete(
    model text, predicate text, file mi_file,
    model_parameters jsonb DEFAULT NULL,
    return_error_details boolean DEFAULT false
) RETURNS text
    AS 'MODULE_PATHNAME', 'mi_complete_file' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;
CREATE FUNCTION mi_complete(
    model text, prompt jsonb,
    model_parameters jsonb DEFAULT NULL,
    response_format jsonb DEFAULT NULL,
    show_details boolean DEFAULT false,
    return_error_details boolean DEFAULT false
) RETURNS text
    AS 'MODULE_PATHNAME', 'mi_complete_prompt' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;

-- mi_classify ---------------------------------------------------------------

CREATE FUNCTION mi_classify(
    input text, list_of_categories jsonb,
    config_object jsonb DEFAULT NULL, return_error_details boolean DEFAULT false
) RETURNS jsonb
    AS 'MODULE_PATHNAME', 'mi_classify_text' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;
CREATE FUNCTION mi_classify(
    input mi_file, list_of_categories jsonb,
    config_object jsonb DEFAULT NULL, return_error_details boolean DEFAULT false
) RETURNS jsonb
    AS 'MODULE_PATHNAME', 'mi_classify_file' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;
CREATE FUNCTION mi_classify(
    input jsonb, list_of_categories jsonb,
    config_object jsonb DEFAULT NULL, return_error_details boolean DEFAULT false
) RETURNS jsonb
    AS 'MODULE_PATHNAME', 'mi_classify_prompt' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;

CREATE FUNCTION mi_classify(
    input text, list_of_categories text[],
    config_object jsonb DEFAULT NULL, return_error_details boolean DEFAULT false
) RETURNS jsonb LANGUAGE sql VOLATILE PARALLEL SAFE COST 100000
    RETURN @extschema@.mi_classify(input, to_jsonb(list_of_categories), config_object, return_error_details);
CREATE FUNCTION mi_classify(
    input mi_file, list_of_categories text[],
    config_object jsonb DEFAULT NULL, return_error_details boolean DEFAULT false
) RETURNS jsonb LANGUAGE sql VOLATILE PARALLEL SAFE COST 100000
    RETURN @extschema@.mi_classify(input, to_jsonb(list_of_categories), config_object, return_error_details);
CREATE FUNCTION mi_classify(
    input jsonb, list_of_categories text[],
    config_object jsonb DEFAULT NULL, return_error_details boolean DEFAULT false
) RETURNS jsonb LANGUAGE sql VOLATILE PARALLEL SAFE COST 100000
    RETURN @extschema@.mi_classify(input, to_jsonb(list_of_categories), config_object, return_error_details);

-- mi_filter -----------------------------------------------------------------

CREATE FUNCTION mi_filter(input text) RETURNS boolean
    AS 'MODULE_PATHNAME', 'mi_filter_text' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;
CREATE FUNCTION mi_filter(predicate text, file mi_file) RETURNS boolean
    AS 'MODULE_PATHNAME', 'mi_filter_file' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;
CREATE FUNCTION mi_filter(prompt jsonb) RETURNS boolean
    AS 'MODULE_PATHNAME', 'mi_filter_prompt' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;
CREATE FUNCTION mi_filter(input text, return_error_details boolean) RETURNS jsonb
    AS 'MODULE_PATHNAME', 'mi_filter_text_details' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;
CREATE FUNCTION mi_filter(predicate text, file mi_file, return_error_details boolean) RETURNS jsonb
    AS 'MODULE_PATHNAME', 'mi_filter_file_details' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;
CREATE FUNCTION mi_filter(prompt jsonb, return_error_details boolean) RETURNS jsonb
    AS 'MODULE_PATHNAME', 'mi_filter_prompt_details' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;

-- Other text functions ------------------------------------------------------

CREATE FUNCTION mi_sentiment(
    text text, categories text[] DEFAULT NULL, return_error_details boolean DEFAULT false
) RETURNS jsonb
    AS 'MODULE_PATHNAME', 'mi_sentiment' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;

CREATE FUNCTION mi_summarize(input text, return_error_details boolean DEFAULT false) RETURNS text
    AS 'MODULE_PATHNAME', 'mi_summarize_text' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;
CREATE FUNCTION mi_summarize(input mi_file, return_error_details boolean DEFAULT false) RETURNS text
    AS 'MODULE_PATHNAME', 'mi_summarize_file' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;

CREATE FUNCTION mi_translate(
    text text, source_language text, target_language text,
    return_error_details boolean DEFAULT false
) RETURNS text
    AS 'MODULE_PATHNAME', 'mi_translate' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;

CREATE FUNCTION mi_redact(
    input text, categories text[] DEFAULT NULL,
    return_error_details boolean DEFAULT false, mode text DEFAULT 'redact'
) RETURNS text
    AS 'MODULE_PATHNAME', 'mi_redact' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;

CREATE FUNCTION mi_extract(
    text text, responseformat jsonb,
    scores boolean DEFAULT false, citation boolean DEFAULT false
) RETURNS jsonb
    AS 'MODULE_PATHNAME', 'mi_extract_text' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;
CREATE FUNCTION mi_extract(
    file mi_file, responseformat jsonb,
    scores boolean DEFAULT false, citation boolean DEFAULT false
) RETURNS jsonb
    AS 'MODULE_PATHNAME', 'mi_extract_file' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;

-- Embeddings ----------------------------------------------------------------

CREATE FUNCTION mi_embed(model text, input text) RETURNS real[]
    AS 'MODULE_PATHNAME', 'mi_embed_text' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;
CREATE FUNCTION mi_embed(model text, input mi_file) RETURNS real[]
    AS 'MODULE_PATHNAME', 'mi_embed_file' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;

CREATE FUNCTION mi_multi_embed(model text, input text, options jsonb DEFAULT NULL) RETURNS jsonb
    AS 'MODULE_PATHNAME', 'mi_multi_embed_text' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;
CREATE FUNCTION mi_multi_embed(model text, input mi_file, options jsonb DEFAULT NULL) RETURNS jsonb
    AS 'MODULE_PATHNAME', 'mi_multi_embed_file' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;

CREATE FUNCTION mi_similarity(input1 text, input2 text, config_object jsonb DEFAULT NULL) RETURNS double precision
    AS 'MODULE_PATHNAME', 'mi_similarity_text' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;
CREATE FUNCTION mi_similarity(input1 mi_file, input2 mi_file, config_object jsonb DEFAULT NULL) RETURNS double precision
    AS 'MODULE_PATHNAME', 'mi_similarity_file' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;

-- Audio and documents -------------------------------------------------------

CREATE FUNCTION mi_transcribe(
    audio_file mi_file, options jsonb DEFAULT NULL, return_error_details boolean DEFAULT false
) RETURNS jsonb
    AS 'MODULE_PATHNAME', 'mi_transcribe' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;

CREATE FUNCTION mi_parse_document(
    file_object mi_file, options jsonb DEFAULT NULL, return_error_details boolean DEFAULT false
) RETURNS jsonb
    AS 'MODULE_PATHNAME', 'mi_parse_document' LANGUAGE C VOLATILE PARALLEL SAFE COST 100000;

-- Aggregates ----------------------------------------------------------------

CREATE FUNCTION mi_agg_transfn(internal, text, text) RETURNS internal
    AS 'MODULE_PATHNAME', 'mi_agg_transfn' LANGUAGE C;
CREATE FUNCTION mi_summarize_agg_transfn(internal, text) RETURNS internal
    AS 'MODULE_PATHNAME', 'mi_agg_transfn' LANGUAGE C;
CREATE FUNCTION mi_agg_finalfn(internal) RETURNS text
    AS 'MODULE_PATHNAME', 'mi_agg_finalfn' LANGUAGE C VOLATILE COST 100000;

CREATE AGGREGATE mi_agg(expr text, instruction text) (
    SFUNC = mi_agg_transfn, STYPE = internal, FINALFUNC = mi_agg_finalfn
);
CREATE AGGREGATE mi_summarize_agg(expr text) (
    SFUNC = mi_summarize_agg_transfn, STYPE = internal, FINALFUNC = mi_agg_finalfn
);

-- Token estimate ------------------------------------------------------------

CREATE FUNCTION mi_count_tokens(function_name text, input_text text) RETURNS integer
    AS 'MODULE_PATHNAME', 'mi_count_t' LANGUAGE C IMMUTABLE PARALLEL SAFE;
CREATE FUNCTION mi_count_tokens(function_name text, model_name text, input_text text) RETURNS integer
    AS 'MODULE_PATHNAME', 'mi_count_tt' LANGUAGE C IMMUTABLE PARALLEL SAFE;
CREATE FUNCTION mi_count_tokens(function_name text, input_text text, source_language text, target_language text) RETURNS integer
    AS 'MODULE_PATHNAME', 'mi_count_tttt' LANGUAGE C IMMUTABLE PARALLEL SAFE;
CREATE FUNCTION mi_count_tokens(function_name text, input_text text, options jsonb) RETURNS integer
    AS 'MODULE_PATHNAME', 'mi_count_tj' LANGUAGE C IMMUTABLE PARALLEL SAFE;
CREATE FUNCTION mi_count_tokens(function_name text, input_text text, categories jsonb, options jsonb) RETURNS integer
    AS 'MODULE_PATHNAME', 'mi_count_tjj' LANGUAGE C IMMUTABLE PARALLEL SAFE;
CREATE FUNCTION mi_count_tokens(function_name text, model_name text, input_text text, options jsonb) RETURNS integer
    AS 'MODULE_PATHNAME', 'mi_count_ttj' LANGUAGE C IMMUTABLE PARALLEL SAFE;
CREATE FUNCTION mi_count_tokens(function_name text, input_text text, return_error_details boolean) RETURNS jsonb
    AS 'MODULE_PATHNAME', 'mi_count_t_details' LANGUAGE C IMMUTABLE PARALLEL SAFE;
CREATE FUNCTION mi_count_tokens(function_name text, model_name text, input_text text, return_error_details boolean) RETURNS jsonb
    AS 'MODULE_PATHNAME', 'mi_count_tt_details' LANGUAGE C IMMUTABLE PARALLEL SAFE;

-- Administration ------------------------------------------------------------

CREATE FUNCTION mi_version() RETURNS text
    AS 'MODULE_PATHNAME', 'mi_version' LANGUAGE C IMMUTABLE STRICT PARALLEL SAFE;

/*
 * Calls cost money and send data elsewhere, so nothing is executable by PUBLIC.
 * These two run with the caller's rights: only the owner of the functions, or a
 * superuser, can use them to any effect.
 */
CREATE FUNCTION mi_set_usage(role_name name, allow boolean) RETURNS void
LANGUAGE plpgsql SET search_path = pg_catalog, pg_temp AS $$
DECLARE
    f regprocedure;
BEGIN
    FOR f IN
        SELECT d.objid::regprocedure
        FROM pg_depend d JOIN pg_extension e ON d.refobjid = e.oid
        JOIN pg_proc p ON p.oid = d.objid
        WHERE d.classid = 'pg_proc'::regclass AND d.deptype = 'e'
          AND d.refclassid = 'pg_extension'::regclass AND e.extname = 'pg_mind'
          AND p.proname NOT IN ('mi_grant_usage', 'mi_revoke_usage', 'mi_set_usage')
    LOOP
        IF allow THEN
            EXECUTE format('GRANT EXECUTE ON FUNCTION %s TO %I', f, role_name);
        ELSE
            EXECUTE format('REVOKE EXECUTE ON FUNCTION %s FROM %I', f, role_name);
        END IF;
    END LOOP;
END $$;

CREATE FUNCTION mi_grant_usage(role_name name) RETURNS void LANGUAGE sql
    RETURN @extschema@.mi_set_usage(role_name, true);
CREATE FUNCTION mi_revoke_usage(role_name name) RETURNS void LANGUAGE sql
    RETURN @extschema@.mi_set_usage(role_name, false);

DO $$
DECLARE
    f regprocedure;
BEGIN
    FOR f IN
        SELECT d.objid::regprocedure
        FROM pg_depend d JOIN pg_extension e ON d.refobjid = e.oid
        WHERE d.classid = 'pg_proc'::regclass AND d.deptype = 'e'
          AND d.refclassid = 'pg_extension'::regclass AND e.extname = 'pg_mind'
    LOOP
        EXECUTE format('REVOKE ALL ON FUNCTION %s FROM PUBLIC', f);
    END LOOP;
END $$;
