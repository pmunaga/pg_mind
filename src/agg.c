/*
 * agg.c - mi_agg and mi_summarize_agg
 *
 * Rows are collected, packed into chunks, and reduced in passes (plan.md, D6).
 */
#include "pg_mind.h"

#include "mb/pg_wchar.h"
#include "miscadmin.h"

typedef struct AggState
{
	char	   *instruction;	/* NULL for mi_summarize_agg */
	List	   *rows;			/* of char * */
} AggState;

#define SUMMARY_TASK "Summarize the records as a whole, concisely and faithfully."

PG_FUNCTION_INFO_V1(mi_agg_transfn);
Datum
mi_agg_transfn(PG_FUNCTION_ARGS)
{
	MemoryContext aggcxt;
	MemoryContext old;
	AggState   *state;

	if (!AggCheckCallContext(fcinfo, &aggcxt))
		elog(ERROR, "mi_agg_transfn called in non-aggregate context");
	old = MemoryContextSwitchTo(aggcxt);
	state = PG_ARGISNULL(0) ? palloc0(sizeof(AggState))
		: (AggState *) PG_GETARG_POINTER(0);

	if (PG_NARGS() > 2)
	{
		char	   *instruction = mi_arg_text(fcinfo, 2);

		if (mi_blank(instruction))
			ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("the instruction must not be empty")));
		if (state->instruction == NULL)
			state->instruction = instruction;
		else if (strcmp(state->instruction, instruction) != 0)
			ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("the instruction must be the same for all rows of a group")));
		else
			pfree(instruction);
	}
	if (!PG_ARGISNULL(1))
	{
		char	   *row = mi_arg_text(fcinfo, 1);

		if (!mi_blank(row))
			state->rows = lappend(state->rows, row);
	}
	MemoryContextSwitchTo(old);
	PG_RETURN_POINTER(state);
}

/* Cut rows that do not fit into one chunk, between characters */
static List *
split_long(List *rows, int limit)
{
	List	   *result = NIL;
	ListCell   *lc;

	foreach(lc, rows)
	{
		char	   *s = lfirst(lc);
		int			len = strlen(s);

		while (len > limit)
		{
			int			n = pg_mbcliplen(s, len, limit);

			result = lappend(result, pnstrdup(s, n));
			s += n;
			len -= n;
		}
		if (len > 0)
			result = lappend(result, s);
	}
	return result;
}

static char *
ask(const char *instruction, const char *records, bool partial, bool combine)
{
	MiRequest  *req = mi_new_request(NULL, MI_SYS_AGG);

	mi_add_text(req, psprintf("Task: %s%s%s\n\n%s",
							  instruction ? instruction : SUMMARY_TASK,
							  combine ? "\nThe records are intermediate results of this task over parts of the data. Combine them." : "",
							  partial ? "\nThese are only some of the records. Keep every detail needed to combine your result with the results for the others." : "",
							  records));
	return mi_chat(req)->text;
}

static char *
reduce(AggState *state)
{
	int			limit = mi_agg_chunk_chars;
	List	   *items = split_long(state->rows, limit);
	bool		combine = false;

	for (;;)
	{
		List	   *next = NIL;
		ListCell   *lc = list_head(items);

		while (lc != NULL)
		{
			StringInfoData chunk;
			int			n = 0;

			CHECK_FOR_INTERRUPTS();
			initStringInfo(&chunk);
			while (lc != NULL)
			{
				char	   *s = lfirst(lc);

				/* Partial results go in at least in pairs, or this never ends */
				if (n > 0 && chunk.len + strlen(s) > (size_t) limit &&
					!(combine && n < 2))
					break;
				appendStringInfo(&chunk, "<row>%s</row>\n", s);
				n++;
				lc = lnext(items, lc);
			}
			next = lappend(next, ask(state->instruction, chunk.data,
									 next != NIL || lc != NULL, combine));
		}
		if (list_length(next) == 1)
			return linitial(next);
		items = next;
		combine = true;
	}
}

PG_FUNCTION_INFO_V1(mi_agg_finalfn);
Datum
mi_agg_finalfn(PG_FUNCTION_ARGS)
{
	MiError    *volatile err = NULL;
	char	   *volatile text = NULL;
	AggState   *state;

	if (!AggCheckCallContext(fcinfo, NULL))
		elog(ERROR, "mi_agg_finalfn called in non-aggregate context");
	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();
	state = (AggState *) PG_GETARG_POINTER(0);
	if (state->rows == NIL)
		PG_RETURN_NULL();

	MI_GUARD(err);
	{
		text = reduce(state);
	}
	MI_GUARD_END(err);
	return mi_return(fcinfo, err, false, text, NULL, false, false);
}
