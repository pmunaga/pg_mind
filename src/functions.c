/*
 * functions.c - the SQL-callable text functions
 *
 * Each function checks its arguments, runs the request inside MI_GUARD, and
 * hands the outcome to mi_return().
 */
#include "pg_mind.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <math.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <time.h>

#include "catalog/pg_type.h"
#include "mb/pg_wchar.h"
#include "miscadmin.h"
#include "utils/array.h"

typedef enum InputKind
{
	IN_TEXT,
	IN_FILE,
	IN_PROMPT
} InputKind;

#define BAD_ARG(...) \
	ereport(ERROR, (errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg(__VA_ARGS__)))

/* Add argument n to a request. Text is wrapped so that it reads as data. */
static void
add_input(MiRequest *req, FunctionCallInfo fcinfo, int n, InputKind kind)
{
	/* Keep files and prompts apart from the instructions before them */
	if (kind != IN_TEXT && req->parts != NIL)
		mi_add_text(req, "Input:");
	if (kind == IN_PROMPT)
		mi_render_prompt(req, PG_GETARG_JSONB_P(n));
	else if (kind == IN_FILE)
		mi_add_file(req, mi_file_from_datum(PG_GETARG_DATUM(n)));
	else
	{
		char	   *text = mi_arg_text(fcinfo, n);

		if (mi_blank(text))
			ereport(ERROR,
					(errcode(ERRCODE_MI_INPUT), errmsg("the input is empty")));
		mi_add_text(req, psprintf("<input>\n%s\n</input>", text));
	}
}

static char *
container_out(JsonbContainer *c)
{
	return JsonbToCString(NULL, c, 0);
}

/* ---- mi_complete */

static void
model_parameters(MiRequest *req, Jsonb *params)
{
	static const char *const keys[] = {
		"temperature", "top_p", "max_tokens", "guardrails", NULL
	};
	JsonbValue *v;
	double		d;

	if (params == NULL)
		return;
	mi_json_check_keys(params, "model_parameters", keys);

	if ((v = mi_json_get(&params->root, "temperature")) != NULL)
	{
		d = mi_json_num(v, -1);
		if (d < 0 || d > 2)
			BAD_ARG("temperature must be a number between 0 and 2");
		req->temperature = d;
	}
	if ((v = mi_json_get(&params->root, "top_p")) != NULL)
	{
		d = mi_json_num(v, -1);
		if (d < 0 || d > 1)
			BAD_ARG("top_p must be a number between 0 and 1");
		req->top_p = d;
	}
	if ((v = mi_json_get(&params->root, "max_tokens")) != NULL)
	{
		d = mi_json_num(v, -1);
		if (d < 1 || d > 1000000 || d != floor(d))
			BAD_ARG("max_tokens must be an integer between 1 and 1000000");
		req->max_tokens = (int) d;
	}
	v = mi_json_get(&params->root, "guardrails");
	if (v != NULL && v->type != jbvNull &&
		!(v->type == jbvBool && !v->val.boolean))
		ereport(ERROR,
				(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				 errmsg("the guardrails model parameter is not supported")));
}

static const char *
response_schema(MiRequest *req, Jsonb *format)
{
	static const char *const keys[] = {"type", "schema", "strict", NULL};
	JsonbContainer *schema;
	JsonbValue *v;
	char	   *type;
	StringInfoData buf;

	if (format == NULL)
		return NULL;
	mi_json_check_keys(format, "response_format", keys);
	type = mi_json_get_str(&format->root, "type");
	if (type != NULL && strcmp(type, "json") != 0)
		BAD_ARG("response_format type must be \"json\"");
	schema = mi_json_obj(mi_json_get(&format->root, "schema"));
	if (schema == NULL)
		BAD_ARG("response_format must have a \"schema\" object");
	v = mi_json_get(&format->root, "strict");
	if (v != NULL)
	{
		if (v->type != jbvBool)
			BAD_ARG("response_format strict must be a boolean");
		req->strict = v->val.boolean;
	}
	initStringInfo(&buf);
	mi_json_schema(&buf, schema);
	return buf.data;
}

static Datum
complete(FunctionCallInfo fcinfo, InputKind kind, int file_arg, int params_arg,
		 int format_arg, int show_arg, int details_arg)
{
	MiError    *volatile err = NULL;
	char	   *volatile text = NULL;
	char	   *volatile json = NULL;
	bool		details = mi_arg_bool(fcinfo, details_arg);
	bool		show = show_arg >= 0 && mi_arg_bool(fcinfo, show_arg);

	if (PG_ARGISNULL(1) || (file_arg >= 0 && PG_ARGISNULL(file_arg)))
		PG_RETURN_NULL();

	MI_GUARD(err);
	{
		MiRequest  *req = mi_new_request(mi_arg_text(fcinfo, 0), NULL);
		MiResponse *res;
		const char *schema = NULL;

		model_parameters(req, mi_arg_jsonb(fcinfo, params_arg));
		if (format_arg >= 0)
			schema = response_schema(req, mi_arg_jsonb(fcinfo, format_arg));
		if (file_arg >= 0)
			mi_add_file(req, mi_file_from_datum(PG_GETARG_DATUM(file_arg)));
		if (kind == IN_PROMPT)
			mi_render_prompt(req, PG_GETARG_JSONB_P(1));
		else
			mi_add_text(req, mi_arg_text(fcinfo, 1));
		req->schema = schema;
		res = mi_chat(req);

		if (schema != NULL)
			json = container_out(&mi_json_parse_model(res->text)->root);
		else
			text = res->text;

		if (show)
		{
			StringInfoData buf;

			initStringInfo(&buf);
			if (schema != NULL)
				appendStringInfo(&buf, "{\"structured_output\": [{\"raw_message\": %s, \"type\": \"json\"}]", json);
			else
			{
				appendStringInfoString(&buf, "{\"choices\": [{\"messages\": ");
				mi_json_string(&buf, text);
				appendStringInfoString(&buf, "}]");
			}
			appendStringInfo(&buf, ", \"created\": " INT64_FORMAT ", \"model\": ",
							 (int64) time(NULL));
			mi_json_string(&buf, res->model);
			appendStringInfo(&buf, ", \"usage\": {\"prompt_tokens\": " INT64_FORMAT
							 ", \"completion_tokens\": " INT64_FORMAT
							 ", \"total_tokens\": " INT64_FORMAT "}}",
							 res->prompt_tokens, res->completion_tokens,
							 res->prompt_tokens + res->completion_tokens);
			json = buf.data;
		}
	}
	MI_GUARD_END(err);
	return mi_return(fcinfo, err, details, text, json, false, false);
}

/* (model, prompt, model_parameters, response_format, show_details, details) */
PG_FUNCTION_INFO_V1(mi_complete_text);
Datum
mi_complete_text(PG_FUNCTION_ARGS)
{
	return complete(fcinfo, IN_TEXT, -1, 2, 3, 4, 5);
}

PG_FUNCTION_INFO_V1(mi_complete_prompt);
Datum
mi_complete_prompt(PG_FUNCTION_ARGS)
{
	return complete(fcinfo, IN_PROMPT, -1, 2, 3, 4, 5);
}

/* (model, predicate, file, model_parameters, details) */
PG_FUNCTION_INFO_V1(mi_complete_file);
Datum
mi_complete_file(PG_FUNCTION_ARGS)
{
	return complete(fcinfo, IN_TEXT, 2, 3, -1, -1, 4);
}

/* ---- mi_classify(input, categories jsonb, config, details) */

static bool
in_list(List *list, const char *s)
{
	ListCell   *lc;

	foreach(lc, list)
		if (strcmp(lfirst(lc), s) == 0)
			return true;
	return false;
}

static void
string_array(StringInfo out, List *list)
{
	ListCell   *lc;
	bool		first = true;

	appendStringInfoChar(out, '[');
	foreach(lc, list)
	{
		if (!first)
			appendStringInfoString(out, ", ");
		first = false;
		mi_json_string(out, lfirst(lc));
	}
	appendStringInfoChar(out, ']');
}

/*
 * Make a JSON key for each name. Asking for one required member per name,
 * instead of a list of records, keeps small models from leaving some out, and
 * a telling key gives better answers than a number. Some providers restrict
 * keys, so only ASCII letters, digits and underscores are used.
 */
static List *
member_keys(List *names)
{
	List	   *keys = NIL;
	ListCell   *lc;

	foreach(lc, names)
	{
		StringInfoData key;
		bool		gap = false;

		initStringInfo(&key);
		for (const char *p = lfirst(lc); *p && key.len < 40; p++)
		{
			if (IS_HIGHBIT_SET(*p) || !isalnum((unsigned char) *p))
			{
				gap = true;
				continue;
			}
			if (gap && key.len > 0)
				appendStringInfoChar(&key, '_');
			gap = false;
			appendStringInfoChar(&key, *p);
		}
		if (key.len == 0 || isdigit((unsigned char) key.data[0]) || in_list(keys, key.data))
		{
			int			n = foreach_current_index(lc) + 1;

			resetStringInfo(&key);
			appendStringInfo(&key, "item_%d", n);
			while (in_list(keys, key.data))
				appendStringInfoChar(&key, '_');
		}
		keys = lappend(keys, key.data);
	}
	return keys;
}

/* Append an object schema in which every key is required and has this schema */
static void
keyed_schema(StringInfo out, List *keys, const char *member)
{
	ListCell   *lc;

	appendStringInfoString(out, "{\"type\": \"object\", \"properties\": {");
	foreach(lc, keys)
	{
		if (foreach_current_index(lc) > 0)
			appendStringInfoString(out, ", ");
		mi_json_string(out, lfirst(lc));
		appendStringInfo(out, ": %s", member);
	}
	appendStringInfoString(out, "}, \"required\": ");
	string_array(out, keys);
	appendStringInfoString(out, ", \"additionalProperties\": false}");
}

static void
classify_examples(StringInfo out, JsonbValue *v, List *labels)
{
	static const char *const keys[] = {"input", "labels", "explanation", NULL};
	JsonbContainer *arr = mi_json_arr(v);

	if (arr == NULL)
		BAD_ARG("examples must be an array");
	appendStringInfoString(out, "Examples:\n");
	for (uint32 i = 0; i < JsonContainerSize(arr); i++)
	{
		JsonbValue *ev = getIthJsonbValueFromContainer(arr, i);
		JsonbContainer *ex = mi_json_obj(ev);
		JsonbContainer *exl = mi_json_arr(mi_json_get(ex, "labels"));

		if (ex == NULL || mi_json_get_str(ex, "input") == NULL || exl == NULL)
			BAD_ARG("each example must have an \"input\" string and a \"labels\" array");
		mi_json_check_keys(JsonbValueToJsonb(ev), "an example", keys);
		for (uint32 j = 0; j < JsonContainerSize(exl); j++)
		{
			char	   *label = mi_json_str(getIthJsonbValueFromContainer(exl, j));

			if (label == NULL || !in_list(labels, label))
				BAD_ARG("example label \"%s\" is not one of the categories",
						label ? label : "");
		}
		mi_json_append(out, ev);
		appendStringInfoChar(out, '\n');
	}
}

static Datum
classify(FunctionCallInfo fcinfo, InputKind kind)
{
	static const char *const config_keys[] = {
		"task_description", "output_mode", "examples", NULL
	};
	static const char *const category_keys[] = {"label", "description", NULL};
	MiError    *volatile err = NULL;
	char	   *volatile json = NULL;
	Jsonb	   *config = mi_arg_jsonb(fcinfo, 2);
	JsonbContainer *cats;
	List	   *labels = NIL;
	bool		multi = false;
	StringInfoData task;
	StringInfoData schema;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1))
		PG_RETURN_NULL();

	cats = &PG_GETARG_JSONB_P(1)->root;
	if (!JsonContainerIsArray(cats) || JsonContainerIsScalar(cats))
		BAD_ARG("list_of_categories must be an array");
	if (JsonContainerSize(cats) < 2 || JsonContainerSize(cats) > 100)
		BAD_ARG("list_of_categories must have between 2 and 100 elements");

	initStringInfo(&task);
	appendStringInfoString(&task, "Categories:\n");
	for (uint32 i = 0; i < JsonContainerSize(cats); i++)
	{
		JsonbValue *v = getIthJsonbValueFromContainer(cats, i);
		JsonbContainer *obj = mi_json_obj(v);
		char	   *label = obj ? mi_json_get_str(obj, "label") : mi_json_str(v);

		if (obj)
			mi_json_check_keys(JsonbValueToJsonb(v), "a category", category_keys);
		if (mi_blank(label))
			BAD_ARG("each category must be a non-empty string or an object with a \"label\"");
		if (in_list(labels, label))
			BAD_ARG("duplicate category \"%s\"", label);
		labels = lappend(labels, label);
		appendStringInfo(&task, "- %s", label);
		if (obj && mi_json_get_str(obj, "description"))
			appendStringInfo(&task, ": %s", mi_json_get_str(obj, "description"));
		appendStringInfoChar(&task, '\n');
	}

	mi_json_check_keys(config, "config_object", config_keys);
	if (config != NULL)
	{
		char	   *mode = mi_json_get_str(&config->root, "output_mode");

		if (mi_json_get(&config->root, "output_mode") != NULL)
		{
			if (mode == NULL || (strcmp(mode, "single") != 0 && strcmp(mode, "multi") != 0))
				BAD_ARG("output_mode must be \"single\" or \"multi\"");
			multi = strcmp(mode, "multi") == 0;
		}
		if (mi_json_get_str(&config->root, "task_description"))
			appendStringInfo(&task, "Task: %s\n",
							 mi_json_get_str(&config->root, "task_description"));
		if (mi_json_get(&config->root, "examples") != NULL)
			classify_examples(&task, mi_json_get(&config->root, "examples"), labels);
	}
	appendStringInfoString(&task, multi ?
						   "Return every category that applies, or an empty list if none does." :
						   "Return exactly one category, the best match.");

	initStringInfo(&schema);
	appendStringInfoString(&schema, "{\"type\": \"object\", \"properties\": {\"labels\": {\"type\": \"array\", \"items\": {\"type\": \"string\", \"enum\": ");
	string_array(&schema, labels);
	appendStringInfoString(&schema, "}}}, \"required\": [\"labels\"], \"additionalProperties\": false}");

	MI_GUARD(err);
	{
		MiRequest  *req = mi_new_request(NULL, MI_SYS_CLASSIFY);
		JsonbContainer *arr;
		List	   *found = NIL;
		StringInfoData out;

		mi_add_text(req, task.data);
		add_input(req, fcinfo, 0, kind);
		arr = mi_json_arr(mi_json_get(mi_chat_json(req, schema.data), "labels"));
		if (arr == NULL)
			ereport(ERROR,
					(errcode(ERRCODE_MI_RESPONSE),
					 errmsg("the model returned no \"labels\" array")));
		for (uint32 i = 0; i < JsonContainerSize(arr); i++)
		{
			char	   *label = mi_json_str(getIthJsonbValueFromContainer(arr, i));
			char	   *match = NULL;
			ListCell   *lc;

			/* Forgive a difference in case, unless it is ambiguous */
			foreach(lc, labels)
			{
				if (label == NULL)
					break;
				if (strcmp(lfirst(lc), label) == 0)
				{
					match = lfirst(lc);
					break;
				}
				if (pg_strcasecmp(lfirst(lc), label) == 0)
					match = lfirst(lc);
			}
			if (match == NULL)
				ereport(ERROR,
						(errcode(ERRCODE_MI_RESPONSE),
						 errmsg("the model returned an unknown category \"%s\"",
								label ? label : "")));
			if (!in_list(found, match))
				found = lappend(found, match);
		}
		if (!multi && list_length(found) != 1)
			ereport(ERROR,
					(errcode(ERRCODE_MI_RESPONSE),
					 errmsg("the model returned %d categories instead of one",
							list_length(found))));
		initStringInfo(&out);
		appendStringInfoString(&out, "{\"labels\": ");
		string_array(&out, found);
		appendStringInfoChar(&out, '}');
		json = out.data;
	}
	MI_GUARD_END(err);
	return mi_return(fcinfo, err, mi_arg_bool(fcinfo, 3), NULL, json, true, false);
}

PG_FUNCTION_INFO_V1(mi_classify_text);
Datum
mi_classify_text(PG_FUNCTION_ARGS)
{
	return classify(fcinfo, IN_TEXT);
}

PG_FUNCTION_INFO_V1(mi_classify_file);
Datum
mi_classify_file(PG_FUNCTION_ARGS)
{
	return classify(fcinfo, IN_FILE);
}

PG_FUNCTION_INFO_V1(mi_classify_prompt);
Datum
mi_classify_prompt(PG_FUNCTION_ARGS)
{
	return classify(fcinfo, IN_PROMPT);
}

/* ---- mi_filter */

/* as_json: the overload with return_error_details, which is the last argument */
static Datum
filter(FunctionCallInfo fcinfo, InputKind kind, bool has_file, bool as_json)
{
	MiError    *volatile err = NULL;
	volatile bool result = false;
	int			details_arg = has_file ? 2 : 1;

	if (PG_ARGISNULL(0) || (has_file && PG_ARGISNULL(1)))
		PG_RETURN_NULL();

	MI_GUARD(err);
	{
		MiRequest  *req = mi_new_request(NULL, MI_SYS_FILTER);
		JsonbValue *v;

		if (has_file)
			mi_add_file(req, mi_file_from_datum(PG_GETARG_DATUM(1)));
		add_input(req, fcinfo, 0, kind);
		v = mi_json_get(mi_chat_json(req,
									 "{\"type\": \"object\", \"properties\": {\"result\": {\"type\": \"boolean\"}}, \"required\": [\"result\"], \"additionalProperties\": false}"),
						"result");
		if (v == NULL || v->type != jbvBool)
			ereport(ERROR,
					(errcode(ERRCODE_MI_RESPONSE),
					 errmsg("the model returned no boolean \"result\"")));
		result = v->val.boolean;
	}
	MI_GUARD_END(err);

	if (as_json || err != NULL)
		return mi_return(fcinfo, err, as_json && mi_arg_bool(fcinfo, details_arg),
						 NULL, result ? "true" : "false", true, false);
	PG_RETURN_BOOL(result);
}

#define FILTER_FN(name, kind, has_file, as_json) \
	PG_FUNCTION_INFO_V1(name); \
	Datum name(PG_FUNCTION_ARGS) { return filter(fcinfo, kind, has_file, as_json); }

FILTER_FN(mi_filter_text, IN_TEXT, false, false)
FILTER_FN(mi_filter_text_details, IN_TEXT, false, true)
FILTER_FN(mi_filter_file, IN_TEXT, true, false)
FILTER_FN(mi_filter_file_details, IN_TEXT, true, true)
FILTER_FN(mi_filter_prompt, IN_PROMPT, false, false)
FILTER_FN(mi_filter_prompt_details, IN_PROMPT, false, true)

/* ---- mi_sentiment(text, categories text[], details) */

PG_FUNCTION_INFO_V1(mi_sentiment);
Datum
mi_sentiment(PG_FUNCTION_ARGS)
{
	MiError    *volatile err = NULL;
	char	   *volatile json = NULL;
	List	   *names = list_make1("overall");
	List	   *keys;
	List	   *ask = NIL;		/* keys in the order asked for */
	StringInfoData task;
	ListCell   *lc;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();
	if (!PG_ARGISNULL(1))
	{
		List	   *cats = mi_text_array(PG_GETARG_ARRAYTYPE_P(1), "categories");

		if (list_length(cats) > 10)
			BAD_ARG("at most 10 sentiment categories are allowed");
		foreach(lc, cats)
		{
			if (mi_blank(lfirst(lc)))
				BAD_ARG("a sentiment category must not be empty");
			if (pg_mbstrlen(lfirst(lc)) > 30)
				BAD_ARG("sentiment category \"%s\" is longer than 30 characters",
						(char *) lfirst(lc));
			if (!in_list(names, lfirst(lc)))
				names = lappend(names, lfirst(lc));
		}
	}

	keys = member_keys(names);
	initStringInfo(&task);
	appendStringInfoString(&task, "Aspects:\n");
	/* Ask for "overall" last: judging the single aspects first helps */
	for (int i = 1; i <= list_length(names); i++)
	{
		char	   *name = list_nth(names, i % list_length(names));
		char	   *key = list_nth(keys, i % list_length(names));

		if (strcmp(key, name) == 0)
			appendStringInfo(&task, "%s\n", key);
		else
			appendStringInfo(&task, "%s: %s\n", key, name);
		ask = lappend(ask, key);
	}

	MI_GUARD(err);
	{
		MiRequest  *req = mi_new_request(NULL, MI_SYS_SENTIMENT);
		StringInfoData buf;
		JsonbContainer *out;

		initStringInfo(&buf);
		keyed_schema(&buf, ask, "{\"type\": \"string\", \"enum\": [\"positive\", \"negative\", \"neutral\", \"mixed\", \"unknown\"]}");
		mi_add_text(req, task.data);
		add_input(req, fcinfo, 0, IN_TEXT);
		out = mi_chat_json(req, buf.data);

		/* One record per requested name, in the order requested */
		resetStringInfo(&buf);
		appendStringInfoString(&buf, "{\"categories\": [");
		foreach(lc, names)
		{
			const char *value = mi_json_get_str(out, list_nth(keys, foreach_current_index(lc)));

			if (value == NULL)
			{
				if (strcmp(lfirst(lc), "overall") == 0)
					ereport(ERROR,
							(errcode(ERRCODE_MI_RESPONSE),
							 errmsg("the model returned no overall sentiment")));
				value = "unknown";
			}
			if (strcmp(value, "positive") != 0 && strcmp(value, "negative") != 0 &&
				strcmp(value, "neutral") != 0 && strcmp(value, "mixed") != 0 &&
				strcmp(value, "unknown") != 0)
				ereport(ERROR,
						(errcode(ERRCODE_MI_RESPONSE),
						 errmsg("the model returned an unknown sentiment \"%s\"", value)));
			appendStringInfoString(&buf, foreach_current_index(lc) ? ", {\"name\": " : "{\"name\": ");
			mi_json_string(&buf, lfirst(lc));
			appendStringInfo(&buf, ", \"sentiment\": \"%s\"}", value);
		}
		appendStringInfoString(&buf, "]}");
		json = buf.data;
	}
	MI_GUARD_END(err);
	return mi_return(fcinfo, err, mi_arg_bool(fcinfo, 2), NULL, json, true, false);
}

/* ---- mi_summarize(input, details) */

PG_FUNCTION_INFO_V1(mi_summarize_text);
Datum
mi_summarize_text(PG_FUNCTION_ARGS)
{
	MiError    *volatile err = NULL;
	char	   *volatile text = NULL;
	char	   *input = mi_arg_text(fcinfo, 0);

	if (input == NULL)
		PG_RETURN_NULL();
	if (mi_blank(input) || pg_mbstrlen(input) <= 110)
		text = input;
	else
	{
		MI_GUARD(err);
		{
			MiRequest  *req = mi_new_request(NULL, MI_SYS_SUMMARIZE);

			add_input(req, fcinfo, 0, IN_TEXT);
			text = mi_chat(req)->text;
			if (pg_mbstrlen(text) > pg_mbstrlen(input))
				text = input;
		}
		MI_GUARD_END(err);
	}
	return mi_return(fcinfo, err, mi_arg_bool(fcinfo, 1), text, NULL, false, false);
}

PG_FUNCTION_INFO_V1(mi_summarize_file);
Datum
mi_summarize_file(PG_FUNCTION_ARGS)
{
	MiError    *volatile err = NULL;
	char	   *volatile text = NULL;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();
	MI_GUARD(err);
	{
		MiRequest  *req = mi_new_request(NULL, MI_SYS_SUMMARIZE);

		add_input(req, fcinfo, 0, IN_FILE);
		mi_add_text(req, "Summarize this file.");
		text = mi_chat(req)->text;
	}
	MI_GUARD_END(err);
	return mi_return(fcinfo, err, mi_arg_bool(fcinfo, 1), text, NULL, false, false);
}

/* ---- mi_translate(text, source, target, details) */

static bool
language_code(const char *s)
{
	size_t		n = strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ");

	if (n < 2 || n > 3 || strlen(s) > 20)
		return false;
	return s[n] == '\0' ||
		((s[n] == '-' || s[n] == '_') && s[n + 1] != '\0' &&
		 s[strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")] == '\0');
}

PG_FUNCTION_INFO_V1(mi_translate);
Datum
mi_translate(PG_FUNCTION_ARGS)
{
	MiError    *volatile err = NULL;
	char	   *volatile text = NULL;
	char	   *input = mi_arg_text(fcinfo, 0);
	char	   *source = mi_arg_text(fcinfo, 1);
	char	   *target = mi_arg_text(fcinfo, 2);

	if (input == NULL || source == NULL || target == NULL)
		PG_RETURN_NULL();
	if (*source != '\0' && !language_code(source))
		BAD_ARG("invalid source language code \"%s\"", source);
	if (!language_code(target))
		BAD_ARG("invalid target language code \"%s\"", target);

	if (mi_blank(input))
		text = input;
	else
	{
		MI_GUARD(err);
		{
			MiRequest  *req = mi_new_request(NULL, MI_SYS_TRANSLATE);

			if (*source == '\0')
				mi_add_text(req, psprintf("Detect the source language, which may be mixed, and translate the input to language code \"%s\".", target));
			else
				mi_add_text(req, psprintf("Translate the input from language code \"%s\" to language code \"%s\".", source, target));
			add_input(req, fcinfo, 0, IN_TEXT);
			text = mi_chat(req)->text;
		}
		MI_GUARD_END(err);
	}
	return mi_return(fcinfo, err, mi_arg_bool(fcinfo, 3), text, NULL, false, false);
}

/* ---- mi_redact(input, categories text[], details, mode) */

static const char *const pii_categories[] = {
	"NAME", "EMAIL", "PHONE_NUMBER", "DATE_OF_BIRTH", "GENDER", "AGE",
	"ADDRESS", "NATIONAL_ID", "PASSPORT", "TAX_IDENTIFIER",
	"PAYMENT_CARD_DATA", "DRIVERS_LICENSE", "IP_ADDRESS", NULL
};

typedef struct Span
{
	int			start;			/* byte offsets, end exclusive */
	int			end;
	const char *category;
	int			rank;			/* the first one found wins a tie */
} Span;

static int
span_cmp(const void *a, const void *b)
{
	const Span *x = a;
	const Span *y = b;

	if (x->start != y->start)
		return x->start < y->start ? -1 : 1;
	if (x->end != y->end)
		return x->end > y->end ? -1 : 1;
	return (x->rank > y->rank) - (x->rank < y->rank);
}

static bool
word_char(unsigned char c)
{
	return IS_HIGHBIT_SET(c) || isalnum(c);
}

static void
add_span(Span **spans, int *n, int *cap, int start, int end, const char *category)
{
	if (*n == *cap)
	{
		*cap *= 2;
		*spans = repalloc(*spans, sizeof(Span) * *cap);
	}
	(*spans)[*n].start = start;
	(*spans)[*n].end = end;
	(*spans)[*n].category = category;
	(*spans)[*n].rank = *n;
	(*n)++;
}

/*
 * Add a span for each occurrence of a value. Whole words are preferred, so
 * that the name "Al" does not match inside "Also". If there is no whole-word
 * match, any occurrence counts.
 */
static int
find_value(const char *input, const char *value, char *category,
		   Span **spans, int *n, int *cap)
{
	int			len = strlen(value);
	int			found = 0;

	for (int whole = 1; whole >= 0 && found == 0; whole--)
	{
		const char *p = input;

		while ((p = strstr(p, value)) != NULL)
		{
			bool		inside = (p > input && word_char(p[-1]) && word_char(value[0])) ||
				(word_char(p[len]) && word_char(value[len - 1]));

			if (whole && inside)
			{
				p += pg_mblen(p);
				continue;
			}
			add_span(spans, n, cap, p - input, p - input + len, category);
			found++;
			p += len;
		}
	}
	return found;
}

/*
 * Values with a fixed format are found here as well, since a model may overlook
 * them. Each matcher looks at position i of the input and returns the end of
 * the value, or 0. They are strict: anything doubtful is left to the model.
 */

static bool
ascii_alnum(char c)
{
	return !IS_HIGHBIT_SET(c) && isalnum((unsigned char) c);
}

/* Here i is the position of an '@', and *start is set */
static int
match_email(const char *s, int i, int *start)
{
	int			b = i;
	int			e = i + 1;
	int			end = 0;

	while (b > 0 && (ascii_alnum(s[b - 1]) || strchr("._%+'-", s[b - 1]) != NULL))
		b--;
	while (b < i && !ascii_alnum(s[b]) && s[b] != '_' && s[b] != '+')
		b++;
	if (b == i)
		return 0;

	/* Labels separated by single dots, the last of them letters only */
	for (int label = 0;; label++)
	{
		int			from = e;
		bool		letters = true;

		while (ascii_alnum(s[e]) || (s[e] == '-' && e > from))
		{
			letters &= isalpha((unsigned char) s[e]) != 0;
			e++;
		}
		if (e == from)
			break;
		if (label > 0 && letters && e - from >= 2)
			end = e;
		if (s[e] != '.')
			break;
		e++;
	}
	*start = b;
	return end;
}

static int
match_ip(const char *s, int i)
{
	char		buf[INET6_ADDRSTRLEN];
	unsigned char addr[16];
	size_t		len;
	int			colons = 0;
	bool		digit = false;

	if (i > 0 && (ascii_alnum(s[i - 1]) || s[i - 1] == '.' || s[i - 1] == ':'))
		return 0;
	len = strspn(s + i, "0123456789abcdefABCDEF:.");
	if (ascii_alnum(s[i + len]))
		return 0;
	/* A full stop or colon may follow the address */
	while (len > 0 && (s[i + len - 1] == '.' ||
					   (s[i + len - 1] == ':' && (len < 2 || s[i + len - 2] != ':'))))
		len--;
	if (len == 0 || len >= sizeof(buf))
		return 0;
	memcpy(buf, s + i, len);
	buf[len] = '\0';
	for (size_t k = 0; k < len; k++)
	{
		colons += buf[k] == ':';
		digit |= isdigit((unsigned char) buf[k]) != 0;
	}
	if (inet_pton(AF_INET, buf, addr) == 1)
		return i + (int) len;
	if (colons >= 2 && digit && inet_pton(AF_INET6, buf, addr) == 1)
		return i + (int) len;

	/* An IPv4 address with a port */
	len = strcspn(buf, ":");
	if (colons == 1 && buf[len] == ':')
	{
		buf[len] = '\0';
		if (inet_pton(AF_INET, buf, addr) == 1)
			return i + (int) len;
	}
	return 0;
}

/* 14 to 19 digits in groups, with a card prefix and a valid check digit */
static int
match_card(const char *s, int i)
{
	int			digits[19];
	int			n = 0;
	int			end = 0;

	if (s[i] < '2' || s[i] > '6' ||
		(i > 0 && (ascii_alnum(s[i - 1]) || s[i - 1] == '.' || s[i - 1] == '+')))
		return 0;
	while (n < 19 && isdigit((unsigned char) s[i]))
	{
		digits[n++] = s[i++] - '0';
		if (n >= 14 && !ascii_alnum(s[i]))
		{
			int			sum = 0;

			for (int k = 0; k < n; k++)
			{
				int			d = digits[n - 1 - k] * (k % 2 + 1);

				sum += d > 9 ? d - 9 : d;
			}
			if (sum % 10 == 0)
				end = i;
		}
		if ((s[i] == ' ' || s[i] == '-') && isdigit((unsigned char) s[i + 1]))
			i++;
	}
	return end;
}

/* An international number: a plus sign and 8 to 15 digits */
static int
match_phone(const char *s, int i)
{
	int			n = 0;
	int			end = 0;

	if (s[i] != '+' || (i > 0 && (ascii_alnum(s[i - 1]) || s[i - 1] == '+')))
		return 0;
	for (i++; n < 15;)
	{
		int			gap;

		if (isdigit((unsigned char) s[i]))
		{
			n++;
			i++;
			if (n >= 8 && !ascii_alnum(s[i]))
				end = i;
			continue;
		}
		gap = strspn(s + i, " -./()");
		if (n == 0 || gap == 0 || !isdigit((unsigned char) s[i + gap]) ||
			(gap > 1 && strcspn(s + i, "()") >= (size_t) gap))
			break;
		i += gap;
	}
	return end;
}

static void
find_patterns(const char *s, List *cats, Span **spans, int *n, int *cap)
{
	bool		email = in_list(cats, "EMAIL");
	bool		ip = in_list(cats, "IP_ADDRESS");
	bool		card = in_list(cats, "PAYMENT_CARD_DATA");
	bool		phone = in_list(cats, "PHONE_NUMBER");

	for (int i = 0; s[i]; i++)
	{
		const char *category = NULL;
		int			start = i;
		int			end = 0;

		if (i % 8192 == 0)
			CHECK_FOR_INTERRUPTS();
		if (email && s[i] == '@' && (end = match_email(s, i, &start)) > 0)
			category = "EMAIL";
		else if (ip && (isxdigit((unsigned char) s[i]) || s[i] == ':') && (end = match_ip(s, i)) > 0)
			category = "IP_ADDRESS";
		else if (card && (end = match_card(s, i)) > 0)
			category = "PAYMENT_CARD_DATA";
		else if (phone && (end = match_phone(s, i)) > 0)
			category = "PHONE_NUMBER";
		if (category != NULL)
		{
			add_span(spans, n, cap, start, end, category);
			i = end - 1;
		}
	}
}

PG_FUNCTION_INFO_V1(mi_redact);
Datum
mi_redact(PG_FUNCTION_ARGS)
{
	MiError    *volatile err = NULL;
	char	   *volatile text = NULL;
	char	   *volatile json = NULL;
	char	   *input = mi_arg_text(fcinfo, 0);
	char	   *mode = mi_arg_text(fcinfo, 3);
	List	   *cats = NIL;
	ListCell   *lc;
	bool		detect = false;

	if (input == NULL)
		PG_RETURN_NULL();
	if (mode != NULL)
	{
		detect = pg_strcasecmp(mode, "detect") == 0;
		if (!detect && pg_strcasecmp(mode, "redact") != 0)
			BAD_ARG("mode must be \"redact\" or \"detect\"");
	}
	if (!PG_ARGISNULL(1))
	{
		foreach(lc, mi_text_array(PG_GETARG_ARRAYTYPE_P(1), "categories"))
		{
			char	   *cat = lfirst(lc);
			int			i;

			for (i = 0; pii_categories[i]; i++)
				if (pg_strcasecmp(pii_categories[i], cat) == 0)
					break;
			if (pii_categories[i] == NULL)
				BAD_ARG("unsupported redaction category \"%s\"", cat);
			if (!in_list(cats, pii_categories[i]))
				cats = lappend(cats, (char *) pii_categories[i]);
		}
	}
	if (cats == NIL)
		for (int i = 0; pii_categories[i]; i++)
			cats = lappend(cats, (char *) pii_categories[i]);

	if (mi_blank(input))
	{
		text = input;
		json = detect ? "{\"spans\": []}" : NULL;
	}
	else
	{
		MI_GUARD(err);
		{
			MiRequest  *req = mi_new_request(NULL, MI_SYS_REDACT);
			StringInfoData buf;
			JsonbContainer *arr;
			int			cap = 16;
			int			n = 0;
			int			merged = 0;
			Span	   *spans = palloc(sizeof(Span) * cap);

			initStringInfo(&buf);
			appendStringInfoString(&buf, "Categories: ");
			string_array(&buf, cats);
			mi_add_text(req, buf.data);
			add_input(req, fcinfo, 0, IN_TEXT);

			resetStringInfo(&buf);
			appendStringInfoString(&buf, "{\"type\": \"object\", \"properties\": {\"entities\": {\"type\": \"array\", \"items\": {\"type\": \"object\", \"properties\": {\"category\": {\"type\": \"string\", \"enum\": ");
			string_array(&buf, cats);
			appendStringInfoString(&buf, "}, \"text\": {\"type\": \"string\"}}, \"required\": [\"category\", \"text\"], \"additionalProperties\": false}}}, \"required\": [\"entities\"], \"additionalProperties\": false}");
			arr = mi_json_arr(mi_json_get(mi_chat_json(req, buf.data), "entities"));
			if (arr == NULL)
				ereport(ERROR,
						(errcode(ERRCODE_MI_RESPONSE),
						 errmsg("the model returned no \"entities\" array")));

			find_patterns(input, cats, &spans, &n, &cap);
			for (uint32 i = 0; i < JsonContainerSize(arr); i++)
			{
				JsonbContainer *e = mi_json_obj(getIthJsonbValueFromContainer(arr, i));
				char	   *cat = mi_json_get_str(e, "category");
				char	   *value = mi_json_get_str(e, "text");

				CHECK_FOR_INTERRUPTS();
				if (cat == NULL || !in_list(cats, cat) || mi_blank(value))
					ereport(ERROR,
							(errcode(ERRCODE_MI_RESPONSE),
							 errmsg("the model returned an invalid entity")));
				/* Fail closed, and do not put the value in the log */
				if (find_value(input, value, cat, &spans, &n, &cap) == 0)
					ereport(ERROR,
							(errcode(ERRCODE_MI_RESPONSE),
							 errmsg("the model reported a %s value that is not in the input", cat)));
			}

			/* Overlapping spans are joined, so that no part is left over */
			qsort(spans, n, sizeof(Span), span_cmp);
			for (int i = 0; i < n; i++)
			{
				if (merged > 0 && spans[i].start < spans[merged - 1].end)
					spans[merged - 1].end = Max(spans[merged - 1].end, spans[i].end);
				else
					spans[merged++] = spans[i];
			}

			initStringInfo(&buf);
			if (detect)
			{
				int			pos = 0;
				int			chars = 0;

				appendStringInfoString(&buf, "{\"spans\": [");
				for (int i = 0; i < merged; i++)
				{
					int			len = spans[i].end - spans[i].start;
					int			end;

					chars += pg_mbstrlen_with_len(input + pos, spans[i].start - pos);
					end = chars + pg_mbstrlen_with_len(input + spans[i].start, len);
					appendStringInfo(&buf, "%s{\"category\": \"%s\", \"start\": %d, \"end\": %d, \"text\": ",
									 i ? ", " : "", spans[i].category, chars, end);
					mi_json_nstring(&buf, input + spans[i].start, len);
					appendStringInfoChar(&buf, '}');
					pos = spans[i].end;
					chars = end;
				}
				appendStringInfoString(&buf, "]}");
				json = buf.data;
			}
			else
			{
				int			pos = 0;

				for (int i = 0; i < merged; i++)
				{
					appendBinaryStringInfo(&buf, input + pos, spans[i].start - pos);
					appendStringInfo(&buf, "[%s]", spans[i].category);
					pos = spans[i].end;
				}
				appendStringInfoString(&buf, input + pos);
				text = buf.data;
			}
		}
		MI_GUARD_END(err);
	}
	return mi_return(fcinfo, err, mi_arg_bool(fcinfo, 2), text, json, false, true);
}

/* ---- mi_extract(input, response format, scores, citation) */

/* Read {name: question}, [question, ...] or [[name, question], ...] */
static void
read_features(Jsonb *format, List **names, List **questions)
{
	JsonbContainer *root = &format->root;

	if (JB_ROOT_IS_OBJECT(format))
	{
		JsonbIterator *it = JsonbIteratorInit(root);
		JsonbValue	v;

		JsonbIteratorNext(&it, &v, true);
		while (JsonbIteratorNext(&it, &v, true) == WJB_KEY)
		{
			*names = lappend(*names, pnstrdup(v.val.string.val, v.val.string.len));
			JsonbIteratorNext(&it, &v, true);
			*questions = lappend(*questions, mi_json_str(&v));
		}
	}
	else if (JB_ROOT_IS_ARRAY(format) && !JB_ROOT_IS_SCALAR(format))
	{
		for (uint32 i = 0; i < JsonContainerSize(root); i++)
		{
			JsonbValue *v = getIthJsonbValueFromContainer(root, i);
			JsonbContainer *pair = mi_json_arr(v);
			char	   *name = mi_json_str(v);
			char	   *question = name;

			if (pair != NULL && JsonContainerSize(pair) == 2)
			{
				name = mi_json_str(getIthJsonbValueFromContainer(pair, 0));
				question = mi_json_str(getIthJsonbValueFromContainer(pair, 1));
			}
			if (name && in_list(*names, name))
				BAD_ARG("duplicate feature name found: %s", name);
			*names = lappend(*names, name);
			*questions = lappend(*questions, question);
		}
	}
	for (int i = 0; i < list_length(*names); i++)
		if (mi_blank(list_nth(*names, i)) || mi_blank(list_nth(*questions, i)))
			BAD_ARG("invalid response format");
	if (*names == NIL)
		BAD_ARG("missing or empty response format");
	if (list_length(*names) > 100)
		BAD_ARG("too many questions: %d, at most 100 are allowed", list_length(*names));
}

static void
append_member(StringInfo b, const char *name)
{
	if (b->len > 0)
		appendStringInfoString(b, ", ");
	mi_json_string(b, name);
	appendStringInfoString(b, ": ");
}

static void
append_score(StringInfo scores, const char *name, JsonbContainer *item)
{
	double		d = mi_json_num(mi_json_get(item, "confidence"), 0);

	append_member(scores, name);
	appendStringInfoString(scores, "{\"score\": ");
	mi_json_number(scores, Min(Max(d, 0), 1));
	appendStringInfoChar(scores, '}');
}

/* Locate the quoted text; a quote that is not in the input is no citation */
static void
append_span(StringInfo spans, const char *name, JsonbContainer *item, const char *input)
{
	char	   *quote = mi_json_get_str(item, "quote");
	const char *hit = mi_blank(quote) ? NULL : strstr(input, quote);

	append_member(spans, name);
	if (hit == NULL)
		appendStringInfoString(spans, "[]");
	else
	{
		int			start = pg_mbstrlen_with_len(input, hit - input);

		appendStringInfo(spans, "[{\"span-start\": %d, \"span-end\": %d}]",
						 start, start + pg_mbstrlen(quote));
	}
}

static Datum
extract(FunctionCallInfo fcinfo, InputKind kind)
{
	MiError    *volatile err = NULL;
	char	   *volatile json = NULL;
	bool		scores = mi_arg_bool(fcinfo, 2);
	bool		citation = mi_arg_bool(fcinfo, 3);
	Jsonb	   *format;
	JsonbContainer *user_schema;
	List	   *names = NIL;
	List	   *questions = NIL;
	List	   *keys = NIL;
	StringInfoData task;
	StringInfoData schema;
	StringInfoData extra;		/* schema members for scores and citations */
	StringInfoData required;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1))
		PG_RETURN_NULL();
	if (citation && kind == IN_FILE)
		ereport(ERROR,
				(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				 errmsg("citations are supported for text input only")));
	format = PG_GETARG_JSONB_P(1);
	user_schema = JB_ROOT_IS_OBJECT(format) ?
		mi_json_obj(mi_json_get(&format->root, "schema")) : NULL;
	if (user_schema != NULL && JB_ROOT_COUNT(format) != 1)
		BAD_ARG("a schema cannot be combined with other response formats");

	initStringInfo(&task);
	initStringInfo(&schema);
	initStringInfo(&extra);
	initStringInfo(&required);
	if (scores)
	{
		appendStringInfoString(&extra, ", \"confidence\": {\"type\": \"number\", \"description\": \"0 to 1\"}");
		appendStringInfoString(&required, ", \"confidence\"");
	}
	if (citation)
	{
		appendStringInfoString(&extra, ", \"quote\": {\"type\": \"string\", \"description\": \"shortest exact quote from the input that supports the value, or empty\"}");
		appendStringInfoString(&required, ", \"quote\"");
	}

	if (user_schema == NULL)
	{
		read_features(format, &names, &questions);
		appendStringInfoString(&task, "Answer each question with a short value taken from the input, using an empty string if the input does not answer it.\nQuestions:\n");
		keys = member_keys(names);
		for (int i = 0; i < list_length(names); i++)
		{
			char	   *key = list_nth(keys, i);
			char	   *name = list_nth(names, i);
			char	   *question = list_nth(questions, i);

			/* Show the name too if the key does not carry all of it */
			if (strcmp(key, name) == 0 || strcmp(name, question) == 0)
				appendStringInfo(&task, "%s: %s\n", key, question);
			else
				appendStringInfo(&task, "%s: %s: %s\n", key, name, question);
		}
		if (scores || citation)
			keyed_schema(&schema, keys,
						 psprintf("{\"type\": \"object\", \"properties\": {\"value\": {\"type\": \"string\"}%s}, \"required\": [\"value\"%s], \"additionalProperties\": false}",
								  extra.data, required.data));
		else
			keyed_schema(&schema, keys, "{\"type\": \"string\"}");
	}
	else
	{
		JsonbContainer *props = mi_json_obj(mi_json_get(user_schema, "properties"));

		if (props == NULL || JsonContainerSize(props) == 0)
			BAD_ARG("the schema must have at least one property");
		appendStringInfoString(&task, "Fill the output schema with values from the input. Property descriptions say what to look for.");
		if (scores || citation)
		{
			JsonbIterator *it = JsonbIteratorInit(props);
			JsonbValue	v;

			if (mi_json_get(user_schema, "$defs") != NULL)
				BAD_ARG("scores and citation cannot be used with a schema that has $defs");
			JsonbIteratorNext(&it, &v, true);
			while (JsonbIteratorNext(&it, &v, true) == WJB_KEY)
			{
				names = lappend(names, pnstrdup(v.val.string.val, v.val.string.len));
				JsonbIteratorNext(&it, &v, true);
			}
			appendStringInfoString(&task, " In details, describe the value of each top-level property.");
			appendStringInfoString(&schema, "{\"type\": \"object\", \"properties\": {\"response\": ");
			mi_json_schema(&schema, user_schema);
			appendStringInfoString(&schema, ", \"details\": ");
			keys = names;		/* they are keys of the user's schema already */
			keyed_schema(&schema, keys,
						 psprintf("{\"type\": \"object\", \"properties\": {%s}, \"required\": [%s], \"additionalProperties\": false}",
								  extra.data + 2, required.data + 2));
			appendStringInfoString(&schema, "}, \"required\": [\"response\", \"details\"], \"additionalProperties\": false}");
		}
		else
			mi_json_schema(&schema, user_schema);
	}

	MI_GUARD(err);
	{
		MiRequest  *req = mi_new_request(NULL, MI_SYS_EXTRACT);
		char	   *input = kind == IN_TEXT ? mi_arg_text(fcinfo, 0) : NULL;
		JsonbContainer *out;
		JsonbContainer *details;	/* object with the members in keys */
		bool		any = false;
		StringInfoData response;
		StringInfoData score_buf;
		StringInfoData span_buf;
		StringInfoData buf;

		mi_add_text(req, task.data);
		add_input(req, fcinfo, 0, kind);
		out = mi_chat_json(req, schema.data);

		initStringInfo(&response);
		initStringInfo(&score_buf);
		initStringInfo(&span_buf);
		details = user_schema ? mi_json_obj(mi_json_get(out, "details")) : out;
		if (details == NULL && (scores || citation))
			ereport(ERROR,
					(errcode(ERRCODE_MI_RESPONSE),
					 errmsg("the model's answer lacks the \"details\" object")));

		for (int i = 0; i < list_length(names); i++)
		{
			char	   *name = list_nth(names, i);
			JsonbValue *member = mi_json_get(details, list_nth(keys, i));
			JsonbContainer *item = mi_json_obj(member);

			any |= member != NULL;
			if (user_schema == NULL)
			{
				char	   *value = mi_json_text(scores || citation ? mi_json_get(item, "value") : member);

				append_member(&response, name);
				/* Small models may echo the question, which is no answer */
				if (mi_blank(value) ||
					(strcmp(value, list_nth(questions, i)) == 0 &&
					 (input == NULL || strstr(input, value) == NULL)))
					appendStringInfoString(&response, "null");
				else
					mi_json_string(&response, value);
			}
			if (scores)
				append_score(&score_buf, name, item);
			if (citation)
				append_span(&span_buf, name, item, input);
		}
		if (user_schema == NULL && !any)
			ereport(ERROR,
					(errcode(ERRCODE_MI_RESPONSE),
					 errmsg("the model answered none of the questions")));

		initStringInfo(&buf);
		appendStringInfoString(&buf, "{\"error\": null, \"response\": ");
		if (user_schema == NULL)
			appendStringInfo(&buf, "{%s}", response.data);
		else if (scores || citation)
		{
			JsonbContainer *r = mi_json_obj(mi_json_get(out, "response"));

			if (r == NULL)
				ereport(ERROR,
						(errcode(ERRCODE_MI_RESPONSE),
						 errmsg("the model's answer lacks the \"response\" object")));
			appendStringInfoString(&buf, container_out(r));
		}
		else
			appendStringInfoString(&buf, container_out(out));
		if (scores)
			appendStringInfo(&buf, ", \"scoring\": {\"scores\": {%s}}", score_buf.data);
		if (citation)
			appendStringInfo(&buf, ", \"citations\": {\"text_spans\": {%s}}", span_buf.data);
		appendStringInfoChar(&buf, '}');
		json = buf.data;
	}
	MI_GUARD_END(err);

	/* Failures go into the "error" member, so this never returns NULL. */
	if (err != NULL && !mi_must_raise(err))
	{
		StringInfoData buf;

		initStringInfo(&buf);
		appendStringInfoString(&buf, "{\"response\": null, \"error\": ");
		mi_json_string(&buf, err->message);
		appendStringInfoChar(&buf, '}');
		return mi_jsonb_datum(buf.data);
	}
	return mi_return(fcinfo, err, false, NULL, json, true, false);
}

PG_FUNCTION_INFO_V1(mi_extract_text);
Datum
mi_extract_text(PG_FUNCTION_ARGS)
{
	return extract(fcinfo, IN_TEXT);
}

PG_FUNCTION_INFO_V1(mi_extract_file);
Datum
mi_extract_file(PG_FUNCTION_ARGS)
{
	return extract(fcinfo, IN_FILE);
}

/* ---- mi_embed(model, input) */

static Datum
embed(FunctionCallInfo fcinfo, InputKind kind)
{
	MiError    *volatile err = NULL;
	ArrayType  *volatile result = NULL;

	if (PG_ARGISNULL(1))
		PG_RETURN_NULL();
	MI_GUARD(err);
	{
		MiModel		model = mi_resolve_model(mi_arg_text(fcinfo, 0), MI_MODEL_EMBEDDING,
										 "mi_embed");
		int			dim;
		float	   *vec = mi_embed_input(model,
										 kind == IN_TEXT ? mi_arg_text(fcinfo, 1) : NULL,
										 kind == IN_FILE ? mi_file_from_datum(PG_GETARG_DATUM(1)) : NULL,
										 &dim);
		Datum	   *elems = palloc(sizeof(Datum) * dim);

		for (int i = 0; i < dim; i++)
			elems[i] = Float4GetDatum(vec[i]);
		result = construct_array(elems, dim, FLOAT4OID, sizeof(float4),
								 true, TYPALIGN_INT);
	}
	MI_GUARD_END(err);
	if (err != NULL)
	{
		mi_report(err, false);
		PG_RETURN_NULL();
	}
	PG_RETURN_ARRAYTYPE_P(result);
}

PG_FUNCTION_INFO_V1(mi_embed_text);
Datum
mi_embed_text(PG_FUNCTION_ARGS)
{
	return embed(fcinfo, IN_TEXT);
}

PG_FUNCTION_INFO_V1(mi_embed_file);
Datum
mi_embed_file(PG_FUNCTION_ARGS)
{
	return embed(fcinfo, IN_FILE);
}

/* ---- mi_multi_embed(model, input, options) */

/* Options are an array holding only the one value that is supported */
static void
check_only(Jsonb *options, const char *key, const char *only)
{
	JsonbValue *v = mi_json_get(&options->root, key);
	JsonbContainer *arr = mi_json_arr(v);

	if (v == NULL)
		return;
	if (arr == NULL)
		BAD_ARG("%s must be an array", key);
	for (uint32 i = 0; i < JsonContainerSize(arr); i++)
	{
		char	   *s = mi_json_str(getIthJsonbValueFromContainer(arr, i));

		if (s == NULL || strcmp(s, only) != 0)
			ereport(ERROR,
					(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
					 errmsg("%s supports only \"%s\"", key, only)));
	}
}

static Datum
multi_embed(FunctionCallInfo fcinfo, InputKind kind)
{
	static const char *const keys[] = {"embedding_scope", "embedding_type", NULL};
	MiError    *volatile err = NULL;
	char	   *volatile value = NULL;
	Jsonb	   *options = mi_arg_jsonb(fcinfo, 2);
	StringInfoData buf;

	if (PG_ARGISNULL(1))
		PG_RETURN_NULL();
	if (options != NULL)
	{
		mi_json_check_keys(options, "options", keys);
		check_only(options, "embedding_scope", "asset");
		check_only(options, "embedding_type", "fused_embedding");
	}

	MI_GUARD(err);
	{
		MiModel		model = mi_resolve_model(mi_arg_text(fcinfo, 0), MI_MODEL_EMBEDDING,
										 "mi_multi_embed");
		MiFile	   *file = kind == IN_FILE ? mi_file_from_datum(PG_GETARG_DATUM(1)) : NULL;
		int			dim;
		float	   *vec = mi_embed_input(model,
										 file ? NULL : mi_arg_text(fcinfo, 1), file, &dim);

		initStringInfo(&buf);
		appendStringInfoString(&buf, "[{\"embedding\": [");
		for (int i = 0; i < dim; i++)
			appendStringInfo(&buf, "%s%.9g", i ? ", " : "", vec[i]);
		appendStringInfoChar(&buf, ']');
		if (file && (mi_file_is(file, "audio/") || mi_file_is(file, "video/")))
			appendStringInfoString(&buf, ", \"embedding_option\": \"fused\", \"embedding_scope\": \"asset\"");
		appendStringInfoString(&buf, "}]");
		value = buf.data;
	}
	MI_GUARD_END(err);

	/* Like mi_extract, the result always has an "error" member. */
	if (err != NULL && mi_must_raise(err))
		mi_report(err, true);
	return mi_return(fcinfo, err, true, NULL, value, true, false);
}

PG_FUNCTION_INFO_V1(mi_multi_embed_text);
Datum
mi_multi_embed_text(PG_FUNCTION_ARGS)
{
	return multi_embed(fcinfo, IN_TEXT);
}

PG_FUNCTION_INFO_V1(mi_multi_embed_file);
Datum
mi_multi_embed_file(PG_FUNCTION_ARGS)
{
	return multi_embed(fcinfo, IN_FILE);
}

/* ---- mi_similarity(input1, input2, config) */

static Datum
similarity(FunctionCallInfo fcinfo, InputKind kind)
{
	static const char *const keys[] = {"model", NULL};
	MiError    *volatile err = NULL;
	volatile double result = 0;
	Jsonb	   *config = mi_arg_jsonb(fcinfo, 2);
	char	   *name = NULL;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1))
		PG_RETURN_NULL();
	if (config != NULL)
	{
		mi_json_check_keys(config, "config_object", keys);
		name = mi_json_get_str(&config->root, "model");
		if (name == NULL && mi_json_get(&config->root, "model") != NULL)
			BAD_ARG("model must be a string");
	}

	MI_GUARD(err);
	{
		MiModel		model = mi_resolve_model(name, MI_MODEL_EMBEDDING,
										 "mi_similarity");
		float	   *vec[2];
		int			dim[2];
		double		dot = 0;
		double		norm[2] = {0, 0};

		for (int i = 0; i < 2; i++)
			vec[i] = mi_embed_input(model,
									kind == IN_TEXT ? mi_arg_text(fcinfo, i) : NULL,
									kind == IN_FILE ? mi_file_from_datum(PG_GETARG_DATUM(i)) : NULL,
									&dim[i]);
		if (dim[0] != dim[1])
			ereport(ERROR,
					(errcode(ERRCODE_MI_RESPONSE),
					 errmsg("the embeddings have different dimensions: %d and %d",
							dim[0], dim[1])));
		for (int i = 0; i < dim[0]; i++)
		{
			dot += (double) vec[0][i] * vec[1][i];
			norm[0] += (double) vec[0][i] * vec[0][i];
			norm[1] += (double) vec[1][i] * vec[1][i];
		}
		if (norm[0] == 0 || norm[1] == 0)
			ereport(ERROR,
					(errcode(ERRCODE_MI_RESPONSE),
					 errmsg("the provider returned an all-zero embedding")));
		result = Min(Max(dot / (sqrt(norm[0]) * sqrt(norm[1])), -1.0), 1.0);
	}
	MI_GUARD_END(err);
	if (err != NULL)
	{
		mi_report(err, false);
		PG_RETURN_NULL();
	}
	PG_RETURN_FLOAT8(result);
}

PG_FUNCTION_INFO_V1(mi_similarity_text);
Datum
mi_similarity_text(PG_FUNCTION_ARGS)
{
	return similarity(fcinfo, IN_TEXT);
}

PG_FUNCTION_INFO_V1(mi_similarity_file);
Datum
mi_similarity_file(PG_FUNCTION_ARGS)
{
	return similarity(fcinfo, IN_FILE);
}
