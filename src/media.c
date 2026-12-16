/*
 * media.c - mi_transcribe and mi_parse_document
 */
#include "pg_mind.h"

#include <math.h>

#define BAD_ARG(...) \
	ereport(ERROR, (errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg(__VA_ARGS__)))

/* ---- mi_transcribe(audio_file, options, details) */

typedef enum Granularity
{
	BY_FILE,
	BY_WORD,
	BY_SPEAKER
} Granularity;

static char *
form_field(const char *s)
{
	return pstrdup(s);
}

static void
add_field(List **form, const char *name, const char *value)
{
	MiFormField *f = palloc0(sizeof(MiFormField));

	f->name = name;
	f->value = form_field(value);
	*form = lappend(*form, f);
}

/* OpenAI-style endpoint. Returns the provider's JSON. */
static JsonbContainer *
transcribe_openai(MiModel model, MiFile *file, Granularity by)
{
	List	   *form = NIL;
	MiFormField *f = palloc0(sizeof(MiFormField));
	const char *name = model.name;

	/* Only this OpenAI model labels speakers */
	if (by == BY_SPEAKER && model.provider == MI_OPENAI && strcmp(name, "whisper-1") == 0)
		name = "gpt-4o-transcribe-diarize";
	add_field(&form, "model", name);
	if (by == BY_SPEAKER)
	{
		add_field(&form, "response_format", "diarized_json");
		add_field(&form, "chunking_strategy", "auto");
	}
	else if (by == BY_WORD || strstr(name, "whisper") != NULL)
		add_field(&form, "response_format", "verbose_json");
	else
		add_field(&form, "response_format", "json");
	if (by == BY_WORD)
		add_field(&form, "timestamp_granularities[]", "word");
	f->name = "file";
	f->data = mi_file_bytes(file, &f->len);
	f->filename = mi_file_name(file);
	f->content_type = file->content_type;
	form = lappend(form, f);
	return &mi_json_parse(mi_http_post(model.provider, "/audio/transcriptions",
									   NULL, form),
						  "the provider's response")->root;
}

/* Gemini takes audio as chat input. Returns JSON of the same shape. */
static JsonbContainer *
transcribe_chat(MiModel model, MiFile *file, Granularity by)
{
	MiRequest  *req = mi_new_request(psprintf("%s::%s", mi_providers[model.provider].name,
											  model.name),
									 "You transcribe speech verbatim. Times are in seconds.");

	mi_add_file(req, file);
	if (by == BY_FILE)
	{
		mi_add_text(req, "Transcribe this recording.");
		return mi_chat_json(req, "{\"type\": \"object\", \"properties\": {\"text\": {\"type\": \"string\"}, \"duration\": {\"type\": \"number\"}}, \"required\": [\"text\", \"duration\"], \"additionalProperties\": false}");
	}
	mi_add_text(req, by == BY_WORD ?
				"Transcribe this recording with one segment per word. Set speaker to an empty string." :
				"Transcribe this recording with one segment per speaker turn. Label speakers A, B, C and so on.");
	return mi_chat_json(req, "{\"type\": \"object\", \"properties\": {\"duration\": {\"type\": \"number\"}, \"segments\": {\"type\": \"array\", \"items\": {\"type\": \"object\", \"properties\": {\"start\": {\"type\": \"number\"}, \"end\": {\"type\": \"number\"}, \"text\": {\"type\": \"string\"}, \"speaker\": {\"type\": \"string\"}}, \"required\": [\"start\", \"end\", \"text\", \"speaker\"], \"additionalProperties\": false}}}, \"required\": [\"duration\", \"segments\"], \"additionalProperties\": false}");
}

PG_FUNCTION_INFO_V1(mi_transcribe);
Datum
mi_transcribe(PG_FUNCTION_ARGS)
{
	static const char *const keys[] = {"timestamp_granularity", NULL};
	MiError    *volatile err = NULL;
	char	   *volatile json = NULL;
	Jsonb	   *options = mi_arg_jsonb(fcinfo, 1);
	Granularity by = BY_FILE;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();
	mi_json_check_keys(options, "options", keys);
	if (options != NULL && mi_json_get(&options->root, "timestamp_granularity") != NULL)
	{
		char	   *s = mi_json_get_str(&options->root, "timestamp_granularity");

		if (s != NULL && strcmp(s, "word") == 0)
			by = BY_WORD;
		else if (s != NULL && strcmp(s, "speaker") == 0)
			by = BY_SPEAKER;
		else
			BAD_ARG("timestamp_granularity must be \"word\" or \"speaker\"");
	}

	MI_GUARD(err);
	{
		MiModel		model = mi_resolve_model(NULL, MI_MODEL_TRANSCRIPTION);
		MiFile	   *file = mi_file_from_datum(PG_GETARG_DATUM(0));
		JsonbContainer *res;
		StringInfoData buf;
		List	   *speakers = NIL;

		if (!mi_file_is(file, "audio/") && !mi_file_is(file, "video/"))
			ereport(ERROR,
					(errcode(ERRCODE_MI_FILE),
					 errmsg("files of type %s cannot be transcribed", file->content_type)));
		if (model.provider == MI_ANTHROPIC || model.provider == MI_OLLAMA)
			ereport(ERROR,
					(errcode(ERRCODE_MI_CONFIG),
					 errmsg("provider \"%s\" does not offer transcription",
							mi_providers[model.provider].name),
					 errhint("Set mi.transcription_model to a model of another provider.")));
		res = model.provider == MI_GEMINI ? transcribe_chat(model, file, by)
			: transcribe_openai(model, file, by);

		initStringInfo(&buf);
		appendStringInfoString(&buf, "{\"audio_duration\": ");
		mi_json_number(&buf, mi_json_num(mi_json_get(res, "duration"), NAN));
		if (by == BY_FILE)
		{
			char	   *text = mi_json_get_str(res, "text");

			if (text == NULL)
				ereport(ERROR,
						(errcode(ERRCODE_MI_RESPONSE),
						 errmsg("the response contains no transcript")));
			appendStringInfoString(&buf, ", \"text\": ");
			mi_json_string(&buf, text);
		}
		else
		{
			JsonbContainer *arr = mi_json_arr(mi_json_get(res, "words"));

			if (by == BY_SPEAKER || arr == NULL)
				arr = mi_json_arr(mi_json_get(res, "segments"));
			if (arr == NULL)
				ereport(ERROR,
						(errcode(ERRCODE_MI_RESPONSE),
						 errmsg("the response contains no segments"),
						 errhint("The transcription model may not support this granularity.")));
			appendStringInfoString(&buf, ", \"segments\": [");
			for (uint32 i = 0; i < JsonContainerSize(arr); i++)
			{
				JsonbContainer *seg = mi_json_obj(getIthJsonbValueFromContainer(arr, i));
				char	   *text = mi_json_get_str(seg, "word");

				if (text == NULL)
					text = mi_json_get_str(seg, "text");
				appendStringInfoString(&buf, i ? ", {\"start\": " : "{\"start\": ");
				mi_json_number(&buf, mi_json_num(mi_json_get(seg, "start"), NAN));
				appendStringInfoString(&buf, ", \"end\": ");
				mi_json_number(&buf, mi_json_num(mi_json_get(seg, "end"), NAN));
				appendStringInfoString(&buf, ", \"text\": ");
				mi_json_string(&buf, text ? text : "");
				if (by == BY_SPEAKER)
				{
					/* Number speakers in order of appearance */
					char	   *who = mi_json_get_str(seg, "speaker");
					ListCell   *lc;
					int			n = 0;

					if (who == NULL)
						who = "";
					foreach(lc, speakers)
					{
						if (strcmp(lfirst(lc), who) == 0)
							break;
						n++;
					}
					if (n == list_length(speakers))
						speakers = lappend(speakers, who);
					appendStringInfo(&buf, ", \"speaker_label\": \"SPEAKER_%02d\"", n);
				}
				appendStringInfoChar(&buf, '}');
			}
			appendStringInfoChar(&buf, ']');
		}
		appendStringInfoChar(&buf, '}');
		json = buf.data;
	}
	MI_GUARD_END(err);
	return mi_return(fcinfo, err, mi_arg_bool(fcinfo, 2), NULL, json, true, false);
}

/* ---- mi_parse_document(file, options, details) */

static bool
option_bool(Jsonb *options, const char *key)
{
	JsonbValue *v = options ? mi_json_get(&options->root, key) : NULL;

	if (v == NULL || v->type == jbvNull)
		return false;
	if (v->type != jbvBool)
		BAD_ARG("%s must be a boolean", key);
	return v->val.boolean;
}

/* Read page_filter: [{"start": n, "end": n}], 0-based, end exclusive */
static List *
page_filter(Jsonb *options)
{
	static const char *const keys[] = {"start", "end", NULL};
	JsonbValue *v = options ? mi_json_get(&options->root, "page_filter") : NULL;
	JsonbContainer *arr = mi_json_arr(v);
	List	   *ranges = NIL;

	if (v == NULL)
		return NIL;
	if (arr == NULL || JsonContainerSize(arr) == 0)
		BAD_ARG("page_filter must be a non-empty array");
	for (uint32 i = 0; i < JsonContainerSize(arr); i++)
	{
		JsonbValue *rv = getIthJsonbValueFromContainer(arr, i);
		JsonbContainer *range = mi_json_obj(rv);
		double		start = mi_json_num(mi_json_get(range, "start"), -1);
		double		end = mi_json_num(mi_json_get(range, "end"), -1);

		if (range != NULL)
			mi_json_check_keys(JsonbValueToJsonb(rv), "page_filter", keys);
		if (start < 0 || end <= start || end > 100000 ||
			start != floor(start) || end != floor(end))
			BAD_ARG("each page_filter element needs integers 0 <= start < end");
		ranges = lappend(ranges, list_make2_int((int) start, (int) end));
	}
	return ranges;
}

static bool
page_wanted(List *ranges, int page)
{
	ListCell   *lc;

	if (ranges == NIL)
		return true;
	foreach(lc, ranges)
		if (page >= linitial_int((List *) lfirst(lc)) &&
			page < lsecond_int((List *) lfirst(lc)))
			return true;
	return false;
}

PG_FUNCTION_INFO_V1(mi_parse_document);
Datum
mi_parse_document(PG_FUNCTION_ARGS)
{
	static const char *const keys[] = {
		"mode", "page_split", "page_filter", "extract_images", NULL
	};
	MiError    *volatile err = NULL;
	char	   *volatile json = NULL;
	Jsonb	   *options = mi_arg_jsonb(fcinfo, 1);
	const char *instruction = "Give the plain text of each page, in reading order.";
	List	   *ranges;
	bool		split;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();
	mi_json_check_keys(options, "options", keys);
	if (options != NULL && mi_json_get(&options->root, "mode") != NULL)
	{
		char	   *mode = mi_json_get_str(&options->root, "mode");

		if (mode == NULL)
			BAD_ARG("mode must be a string");
		if (pg_strcasecmp(mode, "LAYOUT") == 0)
			instruction = "Give each page as Markdown, keeping headings, lists and tables.";
		else if (pg_strcasecmp(mode, "AGENTIC") == 0)
			instruction = "Give each page as Markdown, keeping headings, lists and tables. Where there is a figure or chart, describe what it shows, including its data.";
		else if (pg_strcasecmp(mode, "OCR") != 0)
			BAD_ARG("mode must be \"OCR\", \"LAYOUT\" or \"AGENTIC\"");
	}
	if (option_bool(options, "extract_images"))
		ereport(ERROR,
				(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				 errmsg("extract_images is not supported")));
	ranges = page_filter(options);
	split = option_bool(options, "page_split") || ranges != NIL;

	MI_GUARD(err);
	{
		MiFile	   *file = mi_file_from_datum(PG_GETARG_DATUM(0));
		StringInfoData buf;
		StringInfoData content;

		initStringInfo(&buf);
		initStringInfo(&content);
		if (mi_file_is_text(file))
		{
			/* Nothing to recognise: the file is its own text, on one page */
			if (!page_wanted(ranges, 0))
				ereport(ERROR,
						(errcode(ERRCODE_MI_INPUT),
						 errmsg("page_filter selects no page of the document")));
			if (split)
				appendStringInfoString(&buf, "{\"metadata\": {\"pageCount\": 1}, \"pages\": [{\"index\": 0, \"content\": ");
			else
				appendStringInfoString(&buf, "{\"metadata\": {\"pageCount\": 1}, \"content\": ");
			mi_json_string(&buf, mi_file_text(file));
			appendStringInfoString(&buf, split ? "}]}" : "}");
		}
		else
		{
			MiRequest  *req = mi_new_request(NULL,
											 "You convert documents to text exactly, without summarising, correcting or omitting anything."
											 MI_DATA_RULE);
			JsonbContainer *out;
			JsonbContainer *pages;
			int			done = 0;

			mi_add_file(req, file);
			if (ranges != NIL)
			{
				StringInfoData want;
				ListCell   *lc;

				initStringInfo(&want);
				foreach(lc, ranges)
					appendStringInfo(&want, "%s%d to %d", want.len ? ", " : "",
									 linitial_int((List *) lfirst(lc)),
									 lsecond_int((List *) lfirst(lc)) - 1);
				mi_add_text(req, psprintf("%s Number pages from 0. Return only pages %s. Set page_count to the number of pages in the whole document.",
										  instruction, want.data));
			}
			else
				mi_add_text(req, psprintf("%s Number pages from 0. Set page_count to the number of pages.",
										  instruction));
			out = mi_chat_json(req, "{\"type\": \"object\", \"properties\": {\"page_count\": {\"type\": \"integer\"}, \"pages\": {\"type\": \"array\", \"items\": {\"type\": \"object\", \"properties\": {\"index\": {\"type\": \"integer\"}, \"content\": {\"type\": \"string\"}}, \"required\": [\"index\", \"content\"], \"additionalProperties\": false}}}, \"required\": [\"page_count\", \"pages\"], \"additionalProperties\": false}");
			pages = mi_json_arr(mi_json_get(out, "pages"));
			if (pages == NULL)
				ereport(ERROR,
						(errcode(ERRCODE_MI_RESPONSE),
						 errmsg("the model returned no \"pages\" array")));

			for (uint32 i = 0; i < JsonContainerSize(pages); i++)
			{
				JsonbContainer *page = mi_json_obj(getIthJsonbValueFromContainer(pages, i));
				char	   *text = mi_json_get_str(page, "content");
				int			index = (int) mi_json_num(mi_json_get(page, "index"), i);

				if (text == NULL || !page_wanted(ranges, index))
					continue;
				if (split)
				{
					appendStringInfo(&content, "%s{\"index\": %d, \"content\": ",
									 done ? ", " : "", index);
					mi_json_string(&content, text);
					appendStringInfoChar(&content, '}');
				}
				else
					appendStringInfo(&content, "%s%s", done ? "\n\n" : "", text);
				done++;
			}
			if (done == 0)
				ereport(ERROR,
						(errcode(ranges ? ERRCODE_MI_INPUT : ERRCODE_MI_RESPONSE),
						 errmsg(ranges ? "page_filter selects no page of the document"
								: "the model returned no pages")));

			appendStringInfo(&buf, "{\"metadata\": {\"pageCount\": %d",
							 Max((int) mi_json_num(mi_json_get(out, "page_count"), done), done));
			if (ranges != NIL)
				appendStringInfo(&buf, ", \"processedPageCount\": %d", done);
			if (split)
				appendStringInfo(&buf, "}, \"pages\": [%s]}", content.data);
			else
			{
				appendStringInfoString(&buf, "}, \"content\": ");
				mi_json_string(&buf, content.data);
				appendStringInfoChar(&buf, '}');
			}
		}
		json = buf.data;
	}
	MI_GUARD_END(err);
	return mi_return(fcinfo, err, mi_arg_bool(fcinfo, 2), NULL, json, true, false);
}
