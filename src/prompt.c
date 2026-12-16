/*
 * prompt.c - prompt objects: {"template": "... {0} ...", "args": [...]}
 */
#include "pg_mind.h"

#include "catalog/pg_type.h"
#include "funcapi.h"
#include "utils/lsyscache.h"

/*
 * Find the next {n} placeholder. Other braces are ordinary text, so templates
 * may contain JSON.
 */
static const char *
next_placeholder(const char *s, int *index, int *len)
{
	for (; (s = strchr(s, '{')) != NULL; s++)
	{
		int			digits = strspn(s + 1, "0123456789");

		if (digits > 0 && digits < 6 && s[1 + digits] == '}')
		{
			*index = atoi(s + 1);
			*len = digits + 2;
			return s;
		}
	}
	return NULL;
}

static void
check_template(const char *template, int nargs)
{
	const char *s = template;
	int			index;
	int			len;

	while ((s = next_placeholder(s, &index, &len)) != NULL)
	{
		if (index >= nargs)
			ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("placeholder {%d} has no matching argument", index)));
		s += len;
	}
}

static bool
is_file_type(Oid type)
{
	Oid			relid = get_typ_typrelid(type);
	char	   *name = OidIsValid(relid) ? get_rel_name(relid) : NULL;

	return name != NULL && strcmp(name, "mi_file") == 0;
}

PG_FUNCTION_INFO_V1(mi_prompt);
Datum
mi_prompt(PG_FUNCTION_ARGS)
{
	char	   *template = mi_arg_text(fcinfo, 0);
	Datum	   *args;
	bool	   *nulls;
	Oid		   *types;
	int			nargs = extract_variadic_args(fcinfo, 1, true, &args, &types, &nulls);
	StringInfoData buf;

	if (template == NULL || nargs < 0)
		PG_RETURN_NULL();
	check_template(template, nargs);

	initStringInfo(&buf);
	appendStringInfoString(&buf, "{\"template\": ");
	mi_json_string(&buf, template);
	appendStringInfoString(&buf, ", \"args\": [");
	for (int i = 0; i < nargs; i++)
	{
		if (i > 0)
			appendStringInfoString(&buf, ", ");
		if (nulls[i])
			appendStringInfoString(&buf, "null");
		else if (is_file_type(types[i]))
			mi_file_to_json(&buf, mi_file_from_datum(args[i]));
		else
		{
			Oid			out;
			bool		isvarlena;

			getTypeOutputInfo(types[i], &out, &isvarlena);
			mi_json_string(&buf, OidOutputFunctionCall(out, args[i]));
		}
	}
	appendStringInfoString(&buf, "]}");
	return mi_jsonb_datum(buf.data);
}

/* Substitute the arguments and add the result to a request. */
void
mi_render_prompt(MiRequest *req, Jsonb *prompt)
{
	char	   *template = mi_json_get_str(&prompt->root, "template");
	JsonbContainer *args = mi_json_arr(mi_json_get(&prompt->root, "args"));
	StringInfoData buf;
	const char *s;
	const char *hit;
	int			index;
	int			len;

	if (template == NULL || args == NULL)
		ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("invalid prompt object"),
				 errhint("Build it with prompt('template {0}', arg).")));
	check_template(template, JsonContainerSize(args));

	initStringInfo(&buf);
	for (s = template; (hit = next_placeholder(s, &index, &len)) != NULL; s = hit + len)
	{
		JsonbValue *v = getIthJsonbValueFromContainer(args, index);

		appendBinaryStringInfo(&buf, s, hit - s);
		if (mi_json_is_file(v))
		{
			/* The file goes where the placeholder is */
			if (!mi_blank(buf.data))
				mi_add_text(req, buf.data);
			resetStringInfo(&buf);
			mi_add_file(req, mi_file_from_json(mi_json_obj(v)));
		}
		else
			appendStringInfoString(&buf, mi_json_text(v));
	}
	appendStringInfoString(&buf, s);
	if (!mi_blank(buf.data))
		mi_add_text(req, buf.data);
}
