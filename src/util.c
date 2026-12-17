/*
 * util.c - module start-up, error boundary and argument helpers
 */
#include "pg_mind.h"

#include "catalog/pg_type.h"
#include "utils/array.h"
#include "utils/memutils.h"

PG_MODULE_MAGIC;

void		_PG_init(void);

void
_PG_init(void)
{
	mi_init_gucs();
}

PG_FUNCTION_INFO_V1(mi_version);
Datum
mi_version(PG_FUNCTION_ARGS)
{
	PG_RETURN_TEXT_P(cstring_to_text(PG_MIND_VERSION));
}

/*
 * Called from a PG_CATCH block. Row-level failures and unsupported features
 * are returned; everything else (bad arguments, missing configuration,
 * cancels, out of memory) is thrown again.
 */
MiError *
mi_catch(MemoryContext cxt)
{
	MiError    *err;
	ErrorData  *edata;
	int			code = geterrcode();

	if (code != ERRCODE_FEATURE_NOT_SUPPORTED &&
		(ERRCODE_TO_CATEGORY(code) != ERRCODE_TO_CATEGORY(ERRCODE_MI_CONFIG) ||
		 code == ERRCODE_MI_CONFIG))
		PG_RE_THROW();

	MemoryContextSwitchTo(cxt);
	edata = CopyErrorData();
	FlushErrorState();

	err = palloc(sizeof(MiError));
	err->sqlstate = edata->sqlerrcode;
	err->message = edata->message ? edata->message : pstrdup("unknown error");
	err->hint = edata->hint;
	return err;
}

/* A NULL would hide that the chosen model can never do what was asked. */
bool
mi_must_raise(MiError *err)
{
	return mi_on_error_raise || err->sqlstate == ERRCODE_FEATURE_NOT_SUPPORTED;
}

/* Raise, or warn, depending on the error and on mi.on_error. */
void
mi_report(MiError *err, bool always_raise)
{
	ereport((always_raise || mi_must_raise(err)) ? ERROR : WARNING,
			(errcode(err->sqlstate), errmsg("%s", err->message),
			 err->hint ? errhint("%s", err->hint) : 0));
}

/*
 * Common epilogue. The value is given as plain text or as JSON text. With
 * details, the result is {"value": ..., "error": ...}.
 */
Datum
mi_return(FunctionCallInfo fcinfo, MiError *err, bool details,
		  const char *text, const char *json, bool as_jsonb,
		  bool always_raise)
{
	if (err != NULL && !details)
	{
		mi_report(err, always_raise);
		PG_RETURN_NULL();
	}

	if (details)
	{
		StringInfoData buf;

		initStringInfo(&buf);
		appendStringInfoString(&buf, "{\"value\": ");
		if (err != NULL || (text == NULL && json == NULL))
			appendStringInfoString(&buf, "null");
		else if (json != NULL)
			appendStringInfoString(&buf, json);
		else
			mi_json_string(&buf, text);
		appendStringInfoString(&buf, ", \"error\": ");
		if (err != NULL)
			mi_json_string(&buf, err->message);
		else
			appendStringInfoString(&buf, "null");
		appendStringInfoChar(&buf, '}');
		json = buf.data;
	}

	if (json == NULL && text == NULL)
		PG_RETURN_NULL();
	if (as_jsonb)
	{
		if (json == NULL)
		{
			StringInfoData buf;

			initStringInfo(&buf);
			mi_json_string(&buf, text);
			json = buf.data;
		}
		return mi_jsonb_datum(json);
	}
	PG_RETURN_TEXT_P(cstring_to_text(json != NULL ? json : text));
}

char *
mi_arg_text(FunctionCallInfo fcinfo, int n)
{
	if (n >= PG_NARGS() || PG_ARGISNULL(n))
		return NULL;
	return text_to_cstring(PG_GETARG_TEXT_PP(n));
}

Jsonb *
mi_arg_jsonb(FunctionCallInfo fcinfo, int n)
{
	if (n >= PG_NARGS() || PG_ARGISNULL(n))
		return NULL;
	return PG_GETARG_JSONB_P(n);
}

bool
mi_arg_bool(FunctionCallInfo fcinfo, int n)
{
	return n < PG_NARGS() && !PG_ARGISNULL(n) && PG_GETARG_BOOL(n);
}

/* text[] to a List of C strings */
List *
mi_text_array(ArrayType *array, const char *what)
{
	Datum	   *elems;
	bool	   *nulls;
	int			n;
	List	   *result = NIL;

	deconstruct_array(array, TEXTOID, -1, false, TYPALIGN_INT,
					  &elems, &nulls, &n);
	for (int i = 0; i < n; i++)
	{
		if (nulls[i])
			ereport(ERROR,
					(errcode(ERRCODE_NULL_VALUE_NOT_ALLOWED),
					 errmsg("%s must not contain NULL", what)));
		result = lappend(result, TextDatumGetCString(elems[i]));
	}
	return result;
}

bool
mi_blank(const char *s)
{
	return s == NULL || s[strspn(s, " \t\r\n")] == '\0';
}
