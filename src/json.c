/*
 * json.c - reading and writing JSON on top of the server's jsonb type
 */
#include "pg_mind.h"

#include <math.h>

#include "mb/pg_wchar.h"
#include "miscadmin.h"
#include "utils/json.h"
#include "utils/memutils.h"

Datum
mi_jsonb_datum(const char *text)
{
	return DirectFunctionCall1(jsonb_in, CStringGetDatum(text));
}

/*
 * Parse JSON that came from outside. Bad JSON is a row-level failure, not a
 * bug, so parser errors are reported as MI004.
 */
Jsonb *
mi_json_parse(const char *text, const char *what)
{
	MemoryContext cxt = CurrentMemoryContext;
	Jsonb	   *volatile result = NULL;

	PG_TRY();
	{
		result = DatumGetJsonbP(mi_jsonb_datum(text));
	}
	PG_CATCH();
	{
		if (ERRCODE_TO_CATEGORY(geterrcode()) != ERRCODE_DATA_EXCEPTION &&
			geterrcode() != ERRCODE_PROGRAM_LIMIT_EXCEEDED)
			PG_RE_THROW();
		MemoryContextSwitchTo(cxt);
		FlushErrorState();
	}
	PG_END_TRY();

	if (result == NULL)
		ereport(ERROR,
				(errcode(ERRCODE_MI_RESPONSE),
				 errmsg("%s is not valid JSON: \"%.200s\"", what,
						pnstrdup(text, pg_mbcliplen(text, strlen(text), 200)))));
	return result;
}

/*
 * Parse a JSON object written by a model, which may have put it inside a code
 * fence or surrounded it with prose.
 */
Jsonb *
mi_json_parse_model(const char *text)
{
	const char *start = text + strspn(text, " \t\r\n");
	Jsonb	   *result;

	if (*start != '{')
	{
		const char *open = strchr(start, '{');
		const char *close = strrchr(start, '}');

		if (open != NULL && close != NULL && close > open)
			start = pnstrdup(open, close - open + 1);
	}
	else if (strstr(start, "```") != NULL)
	{
		const char *close = strrchr(start, '}');

		start = pnstrdup(start, close ? close - start + 1 : strlen(start));
	}
	result = mi_json_parse(start, "model output");
	if (!JB_ROOT_IS_OBJECT(result))
		ereport(ERROR,
				(errcode(ERRCODE_MI_RESPONSE),
				 errmsg("model output is not a JSON object")));
	return result;
}

JsonbValue *
mi_json_get(JsonbContainer *obj, const char *key)
{
	if (obj == NULL || !JsonContainerIsObject(obj))
		return NULL;
	return getKeyJsonValueFromContainer(obj, key, strlen(key), NULL);
}

JsonbContainer *
mi_json_obj(JsonbValue *v)
{
	if (v == NULL || v->type != jbvBinary ||
		!JsonContainerIsObject(v->val.binary.data))
		return NULL;
	return v->val.binary.data;
}

JsonbContainer *
mi_json_arr(JsonbValue *v)
{
	if (v == NULL || v->type != jbvBinary ||
		!JsonContainerIsArray(v->val.binary.data) ||
		JsonContainerIsScalar(v->val.binary.data))
		return NULL;
	return v->val.binary.data;
}

/* String value, or NULL if it is not a string */
char *
mi_json_str(JsonbValue *v)
{
	if (v == NULL || v->type != jbvString)
		return NULL;
	return pnstrdup(v->val.string.val, v->val.string.len);
}

char *
mi_json_get_str(JsonbContainer *obj, const char *key)
{
	return mi_json_str(mi_json_get(obj, key));
}

double
mi_json_num(JsonbValue *v, double dflt)
{
	if (v == NULL || v->type != jbvNumeric)
		return dflt;
	return DatumGetFloat8(DirectFunctionCall1(numeric_float8_no_overflow,
											  NumericGetDatum(v->val.numeric)));
}

/* Append a value as JSON */
void
mi_json_append(StringInfo out, JsonbValue *v)
{
	if (v == NULL)
	{
		appendStringInfoString(out, "null");
		return;
	}
	switch (v->type)
	{
		case jbvNull:
			appendStringInfoString(out, "null");
			break;
		case jbvString:
			mi_json_nstring(out, v->val.string.val, v->val.string.len);
			break;
		case jbvBool:
			appendStringInfoString(out, v->val.boolean ? "true" : "false");
			break;
		case jbvNumeric:
			appendStringInfoString(out,
								   DatumGetCString(DirectFunctionCall1(numeric_out,
																	   NumericGetDatum(v->val.numeric))));
			break;
		case jbvBinary:
			JsonbToCString(out, v->val.binary.data, v->val.binary.len);
			break;
		default:
			elog(ERROR, "unexpected jsonb value type %d", (int) v->type);
	}
}

/* A value as people would write it: strings without quotes */
char *
mi_json_text(JsonbValue *v)
{
	StringInfoData buf;

	if (v == NULL || v->type == jbvNull)
		return pstrdup("");
	if (v->type == jbvString)
		return mi_json_str(v);
	initStringInfo(&buf);
	mi_json_append(&buf, v);
	return buf.data;
}

void
mi_json_string(StringInfo out, const char *s)
{
	escape_json(out, s);
}

void
mi_json_nstring(StringInfo out, const char *s, int len)
{
	char	   *copy = pnstrdup(s, len);

	escape_json(out, copy);
	pfree(copy);
}

void
mi_json_number(StringInfo out, double d)
{
	if (isnan(d) || isinf(d))
		appendStringInfoString(out, "null");
	else
		appendStringInfo(out, "%.15g", d);
}

/*
 * Copy a JSON schema, filling in what strict modes insist on: every object
 * lists its required properties and forbids others.
 */
void
mi_json_schema(StringInfo out, JsonbContainer *schema)
{
	JsonbIterator *it = JsonbIteratorInit(schema);
	JsonbValue	v;
	JsonbIteratorToken tok;
	bool		first = true;
	JsonbContainer *props = mi_json_obj(mi_json_get(schema, "properties"));

	check_stack_depth();
	appendStringInfoChar(out, '{');
	tok = JsonbIteratorNext(&it, &v, true);
	Assert(tok == WJB_BEGIN_OBJECT);

	while ((tok = JsonbIteratorNext(&it, &v, true)) == WJB_KEY)
	{
		char	   *key = pnstrdup(v.val.string.val, v.val.string.len);
		JsonbContainer *child;

		JsonbIteratorNext(&it, &v, true);
		if (!first)
			appendStringInfoString(out, ", ");
		first = false;
		mi_json_string(out, key);
		appendStringInfoString(out, ": ");

		child = mi_json_obj(&v);
		if (child != NULL && strcmp(key, "items") == 0)
			mi_json_schema(out, child);
		else if (child != NULL &&
				 (strcmp(key, "properties") == 0 || strcmp(key, "$defs") == 0))
		{
			JsonbIterator *pit = JsonbIteratorInit(child);
			bool		pfirst = true;

			appendStringInfoChar(out, '{');
			JsonbIteratorNext(&pit, &v, true);
			while (JsonbIteratorNext(&pit, &v, true) == WJB_KEY)
			{
				if (!pfirst)
					appendStringInfoString(out, ", ");
				pfirst = false;
				mi_json_nstring(out, v.val.string.val, v.val.string.len);
				appendStringInfoString(out, ": ");
				JsonbIteratorNext(&pit, &v, true);
				if (mi_json_obj(&v) != NULL)
					mi_json_schema(out, mi_json_obj(&v));
				else
					mi_json_append(out, &v);
			}
			appendStringInfoChar(out, '}');
		}
		else
			mi_json_append(out, &v);
	}

	if (props != NULL)
	{
		if (mi_json_get(schema, "additionalProperties") == NULL)
			appendStringInfoString(out, ", \"additionalProperties\": false");
		if (mi_json_get(schema, "required") == NULL)
		{
			bool		pfirst = true;

			appendStringInfoString(out, ", \"required\": [");
			it = JsonbIteratorInit(props);
			JsonbIteratorNext(&it, &v, true);
			while (JsonbIteratorNext(&it, &v, true) == WJB_KEY)
			{
				if (!pfirst)
					appendStringInfoString(out, ", ");
				pfirst = false;
				mi_json_nstring(out, v.val.string.val, v.val.string.len);
				JsonbIteratorNext(&it, &v, true);
			}
			appendStringInfoChar(out, ']');
		}
	}
	appendStringInfoChar(out, '}');
}

/*
 * Merge two objects. Objects present in both are merged too, so that an option
 * can be added next to those already there; otherwise "extra" wins.
 */
void
mi_json_merge(StringInfo out, JsonbContainer *base, JsonbContainer *extra)
{
	JsonbIterator *it;
	JsonbValue	v;
	bool		first = true;

	check_stack_depth();
	appendStringInfoChar(out, '{');
	for (int pass = 0; pass < 2; pass++)
	{
		it = JsonbIteratorInit(pass == 0 ? base : extra);
		JsonbIteratorNext(&it, &v, true);
		while (JsonbIteratorNext(&it, &v, true) == WJB_KEY)
		{
			char	   *key = pnstrdup(v.val.string.val, v.val.string.len);
			JsonbValue *other = mi_json_get(pass == 0 ? extra : base, key);

			JsonbIteratorNext(&it, &v, true);
			if (pass == 1 && other != NULL)
				continue;		/* written in the first pass */
			if (!first)
				appendStringInfoString(out, ", ");
			first = false;
			mi_json_string(out, key);
			appendStringInfoString(out, ": ");
			if (mi_json_obj(&v) != NULL && mi_json_obj(other) != NULL)
				mi_json_merge(out, mi_json_obj(&v), mi_json_obj(other));
			else
				mi_json_append(out, other ? other : &v);
		}
	}
	appendStringInfoChar(out, '}');
}

/* Reject option objects that are not objects, or that have unknown keys. */
void
mi_json_check_keys(Jsonb *obj, const char *what, const char *const *allowed)
{
	JsonbIterator *it;
	JsonbValue	v;

	if (obj == NULL)
		return;
	if (!JB_ROOT_IS_OBJECT(obj))
		ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("%s must be a JSON object", what)));
	it = JsonbIteratorInit(&obj->root);
	JsonbIteratorNext(&it, &v, true);
	while (JsonbIteratorNext(&it, &v, true) == WJB_KEY)
	{
		bool		ok = false;

		for (const char *const *a = allowed; *a && !ok; a++)
			ok = strlen(*a) == v.val.string.len &&
				strncmp(*a, v.val.string.val, v.val.string.len) == 0;
		if (!ok)
			ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("unknown key \"%.*s\" in %s",
							v.val.string.len, v.val.string.val, what)));
		JsonbIteratorNext(&it, &v, true);
	}
}
