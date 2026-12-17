/*
 * provider.c - chat and embedding requests for each provider
 * The wire formats are listed in specs/001-mi-functions/contracts/providers.md.
 */
#include "pg_mind.h"

#include <math.h>

/* ---- Models */

/*
 * Resolve "provider::model", "model" or an empty name. The separator is a
 * double colon because "llama3:8b" and "openai/gpt-x" are ordinary names.
 * The SQL function's name is for the error message; chat needs none, since
 * every provider has it.
 */
MiModel
mi_resolve_model(const char *name, MiModelKind kind, const char *function)
{
	static const char *const setting[] = {
		"mi.model", "mi.embedding_model", "mi.transcription_model"
	};
	MiModel		m;
	const char *sep;

	if (mi_blank(name))
		name = mi_model_names[kind];
	m.provider = (MiProvider) mi_provider;

	if (!mi_blank(name) && (sep = strstr(name, "::")) != NULL)
	{
		int			p;

		for (p = 0; p < MI_NUM_PROVIDERS; p++)
			if (strlen(mi_providers[p].name) == (size_t) (sep - name) &&
				pg_strncasecmp(name, mi_providers[p].name, sep - name) == 0)
				break;
		if (p == MI_NUM_PROVIDERS)
			ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("unknown provider in model name \"%s\"", name),
					 errhint("Providers are openai, anthropic, gemini, ollama, llamafile and openai_compatible.")));
		m.provider = (MiProvider) p;
		name = sep + 2;
	}
	if (mi_blank(name))
		name = NULL;

	/*
	 * A provider without a default model of this kind has no such endpoint,
	 * so that naming a model does not help. The exceptions are servers whose
	 * abilities depend on what they were started with.
	 */
	if (mi_providers[m.provider].models[kind] == NULL &&
		m.provider != MI_OPENAI_COMPATIBLE &&
		(m.provider != MI_LLAMAFILE || name == NULL))
		ereport(ERROR,
				(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				 errmsg("%s is not supported by provider \"%s\"",
						function, mi_providers[m.provider].name),
				 errhint("Set %s to another provider's model, for example \"openai::%s\".",
						 setting[kind], mi_providers[MI_OPENAI].models[kind])));
	if (name == NULL)
		name = mi_providers[m.provider].models[kind];
	if (name == NULL)
		ereport(ERROR,
				(errcode(ERRCODE_MI_CONFIG),
				 errmsg("no model is configured for provider \"%s\"",
						mi_providers[m.provider].name),
				 errhint("Set %s.", setting[kind])));
	m.name = pstrdup(name);
	return m;
}

/* Gemini model names are part of the URL path. */
static char *
gemini_path(const char *model, const char *method)
{
	if (model[strspn(model, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-")] != '\0')
		ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("invalid Gemini model name \"%s\"", model)));
	return psprintf("/models/%s:%s", model, method);
}

/* ---- Requests */

MiRequest *
mi_new_request(const char *model, const char *system)
{
	MiRequest  *req = palloc0(sizeof(MiRequest));

	req->model = mi_resolve_model(model, MI_MODEL_CHAT, NULL);
	req->system = system;
	req->strict = true;
	req->temperature = -1;
	req->top_p = -1;
	return req;
}

void
mi_add_text(MiRequest *req, const char *text)
{
	MiPart	   *part = palloc0(sizeof(MiPart));

	part->text = pstrdup(text);
	req->parts = lappend(req->parts, part);
}

/* Text files are inlined, so that they work with every model. */
void
mi_add_file(MiRequest *req, MiFile *file)
{
	MiPart	   *part;

	if (mi_file_is_text(file))
	{
		mi_add_text(req, psprintf("<document>\n%s\n</document>", mi_file_text(file)));
		return;
	}
	part = palloc0(sizeof(MiPart));
	part->file = file;
	req->parts = lappend(req->parts, part);
}

static void
unsupported_file(MiProvider p, MiFile *file, MiModelKind kind)
{
	const char *hint;

	if (file->url)
		hint = "Load it into a bytea or a stage and use to_file().";
	else if (kind == MI_MODEL_EMBEDDING)
		hint = mi_file_is(file, "image/") ?
			"Image embeddings need a suitable model of gemini or openai_compatible." :
			"Embeddings of other files than images need a suitable gemini model.";
	else if (mi_file_is_pdf(file))
		hint = "PDF files work with openai, anthropic and gemini.";
	else if (mi_file_is(file, "audio/"))
		hint = "Audio files work with gemini, and WAV and MP3 files with suitable openai models.";
	else if (mi_file_is(file, "video/"))
		hint = "Video files work with gemini.";
	else
		hint = "Convert the file to PDF, an image or plain text.";
	ereport(ERROR,
			(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
			 errmsg("%sfiles of type %s%s are not supported by provider \"%s\"",
					kind == MI_MODEL_EMBEDDING ? "embeddings of " : "",
					file->content_type, file->url ? " given by URL" : "",
					mi_providers[p].name),
			 errhint("%s", hint)));
}

/* "data:" URL, or the file's own URL */
static char *
file_url(MiFile *file)
{
	if (file->url != NULL)
		return file->url;
	return psprintf("data:%s;base64,%s", file->content_type, mi_file_base64(file));
}

static void
openai_parts(StringInfo b, MiRequest *req)
{
	ListCell   *lc;
	bool		first = true;

	/* Minimal servers understand only string content */
	if (list_length(req->parts) == 1 && ((MiPart *) linitial(req->parts))->text)
	{
		mi_json_string(b, ((MiPart *) linitial(req->parts))->text);
		return;
	}
	appendStringInfoChar(b, '[');
	foreach(lc, req->parts)
	{
		MiPart	   *p = lfirst(lc);

		appendStringInfoString(b, first ? "{" : ", {");
		first = false;
		if (p->text)
		{
			appendStringInfoString(b, "\"type\": \"text\", \"text\": ");
			mi_json_string(b, p->text);
		}
		else if (mi_file_is(p->file, "image/"))
		{
			appendStringInfoString(b, "\"type\": \"image_url\", \"image_url\": {\"url\": ");
			mi_json_string(b, file_url(p->file));
			appendStringInfoChar(b, '}');
		}
		else if (mi_file_is_pdf(p->file) && p->file->url == NULL &&
				 req->model.provider != MI_LLAMAFILE)
		{
			appendStringInfoString(b, "\"type\": \"file\", \"file\": {\"filename\": ");
			mi_json_string(b, mi_file_name(p->file));
			appendStringInfoString(b, ", \"file_data\": ");
			mi_json_string(b, file_url(p->file));
			appendStringInfoChar(b, '}');
		}
		else if (p->file->url == NULL &&
				 (strcmp(p->file->content_type, "audio/wav") == 0 ||
				  strcmp(p->file->content_type, "audio/mpeg") == 0))
		{
			appendStringInfo(b, "\"type\": \"input_audio\", \"input_audio\": {\"format\": \"%s\", \"data\": \"",
							 strcmp(p->file->content_type, "audio/wav") == 0 ? "wav" : "mp3");
			appendStringInfoString(b, mi_file_base64(p->file));
			appendStringInfoString(b, "\"}");
		}
		else
			unsupported_file(req->model.provider, p->file, MI_MODEL_CHAT);
		appendStringInfoChar(b, '}');
	}
	appendStringInfoChar(b, ']');
}

static void
anthropic_parts(StringInfo b, MiRequest *req)
{
	ListCell   *lc;
	bool		first = true;

	appendStringInfoChar(b, '[');
	foreach(lc, req->parts)
	{
		MiPart	   *p = lfirst(lc);

		appendStringInfoString(b, first ? "{" : ", {");
		first = false;
		if (p->text)
		{
			appendStringInfoString(b, "\"type\": \"text\", \"text\": ");
			mi_json_string(b, p->text);
		}
		else
		{
			bool		image = mi_file_is(p->file, "image/");

			if (!image && !mi_file_is_pdf(p->file))
				unsupported_file(MI_ANTHROPIC, p->file, MI_MODEL_CHAT);
			appendStringInfo(b, "\"type\": \"%s\", \"source\": {",
							 image ? "image" : "document");
			if (p->file->url)
			{
				appendStringInfoString(b, "\"type\": \"url\", \"url\": ");
				mi_json_string(b, p->file->url);
			}
			else
			{
				appendStringInfoString(b, "\"type\": \"base64\", \"media_type\": ");
				mi_json_string(b, p->file->content_type);
				appendStringInfoString(b, ", \"data\": \"");
				appendStringInfoString(b, mi_file_base64(p->file));
				appendStringInfoChar(b, '"');
			}
			appendStringInfoChar(b, '}');
		}
		appendStringInfoChar(b, '}');
	}
	appendStringInfoChar(b, ']');
}

static void
gemini_part(StringInfo b, const char *text, MiFile *file, MiModelKind kind)
{
	if (text)
	{
		appendStringInfoString(b, "{\"text\": ");
		mi_json_string(b, text);
		appendStringInfoChar(b, '}');
		return;
	}
	if (file->url ||
		!(mi_file_is(file, "image/") || mi_file_is(file, "audio/") ||
		  mi_file_is(file, "video/") || mi_file_is_pdf(file)))
		unsupported_file(MI_GEMINI, file, kind);
	appendStringInfoString(b, "{\"inlineData\": {\"mimeType\": ");
	mi_json_string(b, file->content_type);
	appendStringInfoString(b, ", \"data\": \"");
	appendStringInfoString(b, mi_file_base64(file));
	appendStringInfoString(b, "\"}}");
}

/* Sampling options under the provider's own names. Empty names are skipped. */
static void
append_options(StringInfo b, MiRequest *req, const char *temp_name,
			   const char *top_p_name, const char *max_name)
{
	double		temp = req->temperature;
	int			max = req->max_tokens > 0 ? req->max_tokens : mi_max_tokens;

	if (temp < 0 && req->model.provider != MI_ANTHROPIC)
		temp = mi_temperature;
	if (temp >= 0)
		appendStringInfo(b, ", \"%s\": %g", temp_name, temp);
	if (req->top_p >= 0)
		appendStringInfo(b, ", \"%s\": %g", top_p_name, req->top_p);
	if (max == 0 && req->model.provider == MI_ANTHROPIC)
		max = 16000;			/* required by this API */
	if (max > 0)
		appendStringInfo(b, ", \"%s\": %d", max_name, max);
}

/* Merge mi.extra_body into the request. */
static char *
finish_body(StringInfo b)
{
	StringInfoData merged;

	if (mi_blank(mi_extra_body))
		return b->data;
	initStringInfo(&merged);
	mi_json_merge(&merged, &DatumGetJsonbP(mi_jsonb_datum(b->data))->root,
				  &DatumGetJsonbP(mi_jsonb_datum(mi_extra_body))->root);
	return merged.data;
}

/* ---- Responses */

/* Local reasoning models put their reasoning in front of the answer. */
static char *
strip_think(char *text)
{
	char	   *p = text + strspn(text, " \t\r\n");
	char	   *end;

	if (strncmp(p, "<think>", 7) == 0 && (end = strstr(p, "</think>")) != NULL)
	{
		end += strlen("</think>");
		return end + strspn(end, " \t\r\n");
	}
	return text;
}

static void
refused(MiProvider p, const char *why)
{
	ereport(ERROR,
			(errcode(ERRCODE_MI_REFUSED),
			 errmsg("%s declined the request%s%s", mi_providers[p].name,
					why ? ": " : "", why ? why : "")));
}

static bool
str_eq(const char *a, const char *b)
{
	return a != NULL && pg_strcasecmp(a, b) == 0;
}

MiResponse *
mi_chat(MiRequest *req)
{
	MiProvider	p = req->model.provider;
	bool		openai = (p == MI_OPENAI || p == MI_LLAMAFILE || p == MI_OPENAI_COMPATIBLE);
	const char *system = req->system;
	const char *schema = req->schema;
	const char *path;
	StringInfoData b;
	StringInfoData text;
	JsonbContainer *root;
	JsonbContainer *usage;
	JsonbContainer *obj;
	JsonbContainer *arr;
	const char *finish = NULL;
	bool		truncated = false;
	MiResponse *res = palloc0(sizeof(MiResponse));
	ListCell   *lc;
	bool		blank = true;

	foreach(lc, req->parts)
	{
		MiPart	   *part = lfirst(lc);

		if (part->file != NULL || !mi_blank(part->text))
			blank = false;
	}
	if (blank)
		ereport(ERROR,
				(errcode(ERRCODE_MI_INPUT), errmsg("the input is empty")));

	if (schema != NULL && mi_structured_prompt)
	{
		system = psprintf("%s%sRespond with only a JSON object, without a code fence, that conforms to this JSON schema:\n%s",
						  system ? system : "", system ? "\n\n" : "", schema);
		schema = NULL;
	}

	initStringInfo(&b);
	if (p == MI_GEMINI)
	{
		StringInfoData opts;
		bool		first = true;

		path = gemini_path(req->model.name, "generateContent");
		appendStringInfoChar(&b, '{');
		if (system)
		{
			appendStringInfoString(&b, "\"systemInstruction\": {\"parts\": [{\"text\": ");
			mi_json_string(&b, system);
			appendStringInfoString(&b, "}]}, ");
		}
		appendStringInfoString(&b, "\"contents\": [{\"role\": \"user\", \"parts\": [");
		foreach(lc, req->parts)
		{
			MiPart	   *part = lfirst(lc);

			if (!first)
				appendStringInfoString(&b, ", ");
			first = false;
			gemini_part(&b, part->text, part->file, MI_MODEL_CHAT);
		}
		appendStringInfoString(&b, "]}]");
		initStringInfo(&opts);
		append_options(&opts, req, "temperature", "topP", "maxOutputTokens");
		if (schema)
			appendStringInfo(&opts, ", \"responseMimeType\": \"application/json\", \"responseJsonSchema\": %s",
							 schema);
		if (opts.len > 0)
			appendStringInfo(&b, ", \"generationConfig\": {%s}", opts.data + 2);
		appendStringInfoChar(&b, '}');
	}
	else
	{
		appendStringInfoString(&b, "{\"model\": ");
		mi_json_string(&b, req->model.name);
		if (p == MI_ANTHROPIC && system)
		{
			appendStringInfoString(&b, ", \"system\": ");
			mi_json_string(&b, system);
		}
		appendStringInfoString(&b, ", \"messages\": [");
		if (p != MI_ANTHROPIC && system)
		{
			appendStringInfoString(&b, "{\"role\": \"system\", \"content\": ");
			mi_json_string(&b, system);
			appendStringInfoString(&b, "}, ");
		}
		appendStringInfoString(&b, "{\"role\": \"user\", \"content\": ");
		if (openai)
			openai_parts(&b, req);
		else if (p == MI_ANTHROPIC)
			anthropic_parts(&b, req);
		else
		{
			/* Ollama: one string, with images on the side */
			StringInfoData str;
			StringInfoData images;

			initStringInfo(&str);
			initStringInfo(&images);
			foreach(lc, req->parts)
			{
				MiPart	   *part = lfirst(lc);

				if (part->text)
					appendStringInfo(&str, "%s%s", str.len ? "\n" : "", part->text);
				else if (mi_file_is(part->file, "image/") && part->file->url == NULL)
					appendStringInfo(&images, "%s\"%s\"", images.len ? ", " : "",
									 mi_file_base64(part->file));
				else
					unsupported_file(p, part->file, MI_MODEL_CHAT);
			}
			mi_json_string(&b, str.data);
			if (images.len > 0)
				appendStringInfo(&b, ", \"images\": [%s]", images.data);
		}
		appendStringInfoString(&b, "}]");

		if (openai)
		{
			path = "/chat/completions";
			append_options(&b, req, "temperature", "top_p",
						   p == MI_OPENAI ? "max_completion_tokens" : "max_tokens");
			if (schema)
				appendStringInfo(&b, ", \"response_format\": {\"type\": \"json_schema\", \"json_schema\": {\"name\": \"result\", \"strict\": %s, \"schema\": %s}}",
								 req->strict ? "true" : "false", schema);
		}
		else if (p == MI_ANTHROPIC)
		{
			path = "/v1/messages";
			append_options(&b, req, "temperature", "top_p", "max_tokens");
			if (schema)
				appendStringInfo(&b, ", \"output_config\": {\"format\": {\"type\": \"json_schema\", \"schema\": %s}}",
								 schema);
		}
		else
		{
			StringInfoData opts;

			path = "/api/chat";
			appendStringInfoString(&b, ", \"stream\": false");
			if (schema)
				appendStringInfo(&b, ", \"format\": %s", schema);
			initStringInfo(&opts);
			append_options(&opts, req, "temperature", "top_p", "num_predict");
			if (opts.len > 0)
				appendStringInfo(&b, ", \"options\": {%s}", opts.data + 2);
		}
		appendStringInfoChar(&b, '}');
	}

	root = &mi_json_parse(mi_http_post(p, path, finish_body(&b), NIL),
						  "the provider's response")->root;

	initStringInfo(&text);
	res->model = mi_json_get_str(root, p == MI_GEMINI ? "modelVersion" : "model");
	if (res->model == NULL)
		res->model = req->model.name;

	if (openai)
	{
		arr = mi_json_arr(mi_json_get(root, "choices"));
		obj = arr ? mi_json_obj(getIthJsonbValueFromContainer(arr, 0)) : NULL;
		finish = mi_json_get_str(obj, "finish_reason");
		obj = mi_json_obj(mi_json_get(obj, "message"));
		if (obj && mi_json_get_str(obj, "refusal"))
			refused(p, mi_json_get_str(obj, "refusal"));
		if (str_eq(finish, "content_filter"))
			refused(p, "content filter");
		truncated = str_eq(finish, "length");
		if (obj && mi_json_get_str(obj, "content"))
			appendStringInfoString(&text, mi_json_get_str(obj, "content"));
		else if (!truncated)
			obj = NULL;
		usage = mi_json_obj(mi_json_get(root, "usage"));
		res->prompt_tokens = (int64) mi_json_num(mi_json_get(usage, "prompt_tokens"), 0);
		res->completion_tokens = (int64) mi_json_num(mi_json_get(usage, "completion_tokens"), 0);
	}
	else if (p == MI_OLLAMA)
	{
		obj = mi_json_obj(mi_json_get(root, "message"));
		truncated = str_eq(mi_json_get_str(root, "done_reason"), "length");
		if (obj && mi_json_get_str(obj, "content"))
			appendStringInfoString(&text, mi_json_get_str(obj, "content"));
		else
			obj = NULL;
		res->prompt_tokens = (int64) mi_json_num(mi_json_get(root, "prompt_eval_count"), 0);
		res->completion_tokens = (int64) mi_json_num(mi_json_get(root, "eval_count"), 0);
	}
	else
	{
		/* Claude and Gemini return a list of blocks */
		if (p == MI_ANTHROPIC)
		{
			finish = mi_json_get_str(root, "stop_reason");
			if (str_eq(finish, "refusal"))
				refused(p, mi_json_get_str(mi_json_obj(mi_json_get(root, "stop_details")),
										   "explanation"));
			truncated = str_eq(finish, "max_tokens") ||
				str_eq(finish, "model_context_window_exceeded");
			arr = mi_json_arr(mi_json_get(root, "content"));
			usage = mi_json_obj(mi_json_get(root, "usage"));
			res->prompt_tokens = (int64) (mi_json_num(mi_json_get(usage, "input_tokens"), 0) +
										  mi_json_num(mi_json_get(usage, "cache_read_input_tokens"), 0) +
										  mi_json_num(mi_json_get(usage, "cache_creation_input_tokens"), 0));
			res->completion_tokens = (int64) mi_json_num(mi_json_get(usage, "output_tokens"), 0);
		}
		else
		{
			char	   *block = mi_json_get_str(mi_json_obj(mi_json_get(root, "promptFeedback")),
												"blockReason");

			if (block)
				refused(p, block);
			arr = mi_json_arr(mi_json_get(root, "candidates"));
			obj = arr ? mi_json_obj(getIthJsonbValueFromContainer(arr, 0)) : NULL;
			finish = mi_json_get_str(obj, "finishReason");
			truncated = str_eq(finish, "MAX_TOKENS");
			if (finish && !truncated && !str_eq(finish, "STOP"))
				refused(p, finish);
			arr = mi_json_arr(mi_json_get(mi_json_obj(mi_json_get(obj, "content")), "parts"));
			usage = mi_json_obj(mi_json_get(root, "usageMetadata"));
			res->prompt_tokens = (int64) mi_json_num(mi_json_get(usage, "promptTokenCount"), 0);
			res->completion_tokens = (int64) (mi_json_num(mi_json_get(usage, "candidatesTokenCount"), 0) +
											  mi_json_num(mi_json_get(usage, "thoughtsTokenCount"), 0));
		}
		obj = truncated ? root : NULL;
		for (uint32 i = 0; arr && i < JsonContainerSize(arr); i++)
		{
			JsonbContainer *part = mi_json_obj(getIthJsonbValueFromContainer(arr, i));
			char	   *s = mi_json_get_str(part, "text");
			JsonbValue *thought = mi_json_get(part, "thought");

			if (s == NULL || (thought && thought->type == jbvBool && thought->val.boolean))
				continue;
			if (p == MI_ANTHROPIC && !str_eq(mi_json_get_str(part, "type"), "text"))
				continue;
			appendStringInfoString(&text, s);
			obj = root;
		}
	}

	if (obj == NULL)
		ereport(ERROR,
				(errcode(ERRCODE_MI_RESPONSE),
				 errmsg("the response from %s contains no message text",
						mi_providers[p].name)));
	if (truncated)
		ereport(req->schema || text.len == 0 ? ERROR : WARNING,
				(errcode(ERRCODE_MI_RESPONSE),
				 errmsg("the output of model \"%s\" was cut off at the token limit",
						req->model.name),
				 errhint("Raise mi.max_tokens, or the max_tokens model parameter.")));

	res->text = strip_think(text.data);
	return res;
}

/* Chat with a schema, returning the parsed object */
JsonbContainer *
mi_chat_json(MiRequest *req, const char *schema)
{
	req->schema = schema;
	return &mi_json_parse_model(mi_chat(req)->text)->root;
}

/* ---- Embeddings */

static float *
read_vector(JsonbContainer *arr, int *dim, const char *provider)
{
	float	   *vec;
	int			n = arr ? JsonContainerSize(arr) : 0;

	if (n == 0)
		ereport(ERROR,
				(errcode(ERRCODE_MI_RESPONSE),
				 errmsg("the response from %s contains no embedding", provider)));
	vec = palloc(sizeof(float) * n);
	for (int i = 0; i < n; i++)
	{
		double		d = mi_json_num(getIthJsonbValueFromContainer(arr, i), NAN);

		if (isnan(d) || fabs(d) > 1e30)
			ereport(ERROR,
					(errcode(ERRCODE_MI_RESPONSE),
					 errmsg("the embedding from %s contains an invalid number", provider)));
		vec[i] = (float) d;
	}
	*dim = n;
	return vec;
}

/* Embed one text or one file */
float *
mi_embed_input(MiModel model, const char *text, MiFile *file, int *dim)
{
	MiProvider	p = model.provider;
	const char *path;
	StringInfoData b;
	JsonbContainer *root;
	JsonbContainer *obj;
	JsonbContainer *arr;

	if (text != NULL && mi_blank(text))
		ereport(ERROR,
				(errcode(ERRCODE_MI_INPUT), errmsg("the input is empty")));

	initStringInfo(&b);
	if (p == MI_GEMINI)
	{
		path = gemini_path(model.name, "embedContent");
		appendStringInfoString(&b, "{\"content\": {\"parts\": [");
		gemini_part(&b, text, file, MI_MODEL_EMBEDDING);
		appendStringInfoString(&b, "]}}");
	}
	else
	{
		path = p == MI_OLLAMA ? "/api/embed" : "/embeddings";
		appendStringInfoString(&b, "{\"model\": ");
		mi_json_string(&b, model.name);
		appendStringInfoString(&b, ", \"input\": [");
		if (text != NULL)
			mi_json_string(&b, text);
		else
		{
			/*
			 * OpenAI has no image embeddings. Compatible servers that do
			 * (Jina and others) take {"image": url-or-data-url}.
			 */
			if (p != MI_OPENAI_COMPATIBLE || !mi_file_is(file, "image/"))
				unsupported_file(p, file, MI_MODEL_EMBEDDING);
			appendStringInfoString(&b, "{\"image\": ");
			mi_json_string(&b, file_url(file));
			appendStringInfoChar(&b, '}');
		}
		appendStringInfoString(&b, "]}");
	}

	root = &mi_json_parse(mi_http_post(p, path, b.data, NIL),
						  "the provider's response")->root;
	if (p == MI_GEMINI)
		arr = mi_json_arr(mi_json_get(mi_json_obj(mi_json_get(root, "embedding")), "values"));
	else if (p == MI_OLLAMA)
	{
		arr = mi_json_arr(mi_json_get(root, "embeddings"));
		arr = arr ? mi_json_arr(getIthJsonbValueFromContainer(arr, 0)) : NULL;
	}
	else
	{
		arr = mi_json_arr(mi_json_get(root, "data"));
		obj = arr ? mi_json_obj(getIthJsonbValueFromContainer(arr, 0)) : NULL;
		arr = mi_json_arr(mi_json_get(obj, "embedding"));
	}
	return read_vector(arr, dim, mi_providers[p].name);
}
