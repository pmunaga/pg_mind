/*
 * tokens.c - mi_count_tokens: a local estimate, with no network call
 *
 * Every model has its own tokenizer, so no single exact answer exists. The
 * rules below land within roughly 20 % of common tokenizers for prose.
 */
#include "pg_mind.h"

#include <ctype.h>

#include "mb/pg_wchar.h"

/*
 * Letters: one token per started group of 6. Digits: one per group of 3.
 * Punctuation: one each. Other scripts: one per character from U+2E80 up (CJK
 * and others), otherwise one per two characters.
 */
int64
mi_estimate_tokens(const char *text)
{
	int64		tokens = 0;
	int64		half = 0;
	const char *p = text;

	while (*p)
	{
		unsigned char c = (unsigned char) *p;
		int			n = 0;

		if (IS_HIGHBIT_SET(c))
		{
			int			len = pg_mblen(p);

			if (GetDatabaseEncoding() != PG_UTF8 || utf8_to_unicode((const unsigned char *) p) < 0x2E80)
				half++;
			else
				tokens++;
			for (; len > 0 && *p; len--)
				p++;
		}
		else if (isalpha(c))
		{
			while (!IS_HIGHBIT_SET(*p) && isalpha((unsigned char) *p))
				p++, n++;
			tokens += (n + 5) / 6;
		}
		else if (isdigit(c))
		{
			while (!IS_HIGHBIT_SET(*p) && isdigit((unsigned char) *p))
				p++, n++;
			tokens += (n + 2) / 3;
		}
		else
		{
			if (!isspace(c))
				tokens++;
			p++;
		}
	}
	return tokens + (half + 1) / 2;
}

static const struct
{
	const char *name;
	const char *system;			/* built-in instructions, counted too */
}			functions[] = {
	{"mi_complete", NULL},
	{"mi_embed", NULL},
	{"mi_similarity", NULL},
	{"mi_filter", MI_SYS_FILTER},
	{"mi_classify", MI_SYS_CLASSIFY},
	{"mi_sentiment", MI_SYS_SENTIMENT},
	{"mi_summarize", MI_SYS_SUMMARIZE},
	{"mi_redact", MI_SYS_REDACT},
	{"mi_translate", MI_SYS_TRANSLATE},
	{"mi_extract", MI_SYS_EXTRACT},
};

/*
 * All overloads arrive here: a function name followed by any mix of texts and
 * jsonb objects. The C code needs to know only which arguments are jsonb; that
 * is encoded in the SQL declaration's symbol.
 */
static Datum
count_tokens(FunctionCallInfo fcinfo, int ntext, int njson, bool has_model, bool details)
{
	char	   *name;
	int64		total = 0;
	int			i;

	for (i = 0; i < 1 + ntext; i++)
		if (PG_ARGISNULL(i))
			PG_RETURN_NULL();
	name = mi_arg_text(fcinfo, 0);
	for (i = 0; i < (int) lengthof(functions); i++)
		if (strcmp(functions[i].name, name) == 0)
			break;
	if (i == (int) lengthof(functions))
		ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("unsupported function name \"%s\"", name),
				 errhint("Use a lower-case name such as mi_complete.")));
	if (functions[i].system)
		total += mi_estimate_tokens(functions[i].system);

	/* mi_similarity and mi_translate have further texts where others have a model */
	if (strcmp(name, "mi_similarity") == 0 || strcmp(name, "mi_translate") == 0)
		has_model = false;
	else if (ntext > 2)
		ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("too many text arguments for %s", name)));
	for (i = has_model ? 2 : 1; i <= ntext; i++)
		total += mi_estimate_tokens(mi_arg_text(fcinfo, i));
	for (i = 1 + ntext; i < 1 + ntext + njson; i++)
		if (!PG_ARGISNULL(i))
		{
			Jsonb	   *jb = PG_GETARG_JSONB_P(i);

			/* The "model" option of mi_similarity is not input */
			if (strcmp(name, "mi_similarity") != 0)
				total += mi_estimate_tokens(JsonbToCString(NULL, &jb->root, VARSIZE(jb)));
		}

	if (details)
		return mi_return(fcinfo, NULL, mi_arg_bool(fcinfo, PG_NARGS() - 1), NULL,
						 psprintf(INT64_FORMAT, total), true, false);
	PG_RETURN_INT32((int32) Min(total, PG_INT32_MAX));
}

#define COUNT_FN(name, ntext, njson, has_model, details) \
	PG_FUNCTION_INFO_V1(name); \
	Datum name(PG_FUNCTION_ARGS) \
	{ return count_tokens(fcinfo, ntext, njson, has_model, details); }

COUNT_FN(mi_count_t, 1, 0, false, false)
COUNT_FN(mi_count_tt, 2, 0, true, false)
COUNT_FN(mi_count_tttt, 3, 0, false, false)
COUNT_FN(mi_count_tj, 1, 1, false, false)
COUNT_FN(mi_count_tjj, 1, 2, false, false)
COUNT_FN(mi_count_ttj, 2, 1, true, false)
COUNT_FN(mi_count_t_details, 1, 0, false, true)
COUNT_FN(mi_count_tt_details, 2, 0, true, true)
