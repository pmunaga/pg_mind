/*
 * file.c - the mi_file type, stages and to_file()
 *
 * A stage "@docs" is the directory <mi.stage_dir>/docs. Users can build mi_file
 * values by hand, so paths are checked when a file is read, not only here.
 */
#include "pg_mind.h"

#include <sys/stat.h>
#include <unistd.h>

#include "access/htup_details.h"
#include "common/base64.h"
#include "executor/executor.h"
#include "funcapi.h"
#include "mb/pg_wchar.h"
#include "storage/fd.h"
#include "utils/timestamp.h"

#define FILE_ATTS 8

static const struct
{
	const char *ext;
	const char *type;
}			mime_types[] = {
	{"txt", "text/plain"}, {"text", "text/plain"}, {"log", "text/plain"},
	{"md", "text/markdown"}, {"csv", "text/csv"}, {"html", "text/html"},
	{"htm", "text/html"}, {"xml", "application/xml"}, {"json", "application/json"},
	{"pdf", "application/pdf"},
	{"png", "image/png"}, {"jpg", "image/jpeg"}, {"jpeg", "image/jpeg"},
	{"gif", "image/gif"}, {"webp", "image/webp"}, {"bmp", "image/bmp"},
	{"wav", "audio/wav"}, {"mp3", "audio/mpeg"}, {"m4a", "audio/mp4"},
	{"flac", "audio/flac"}, {"ogg", "audio/ogg"}, {"aac", "audio/aac"},
	{"mp4", "video/mp4"}, {"mov", "video/quicktime"}, {"mkv", "video/x-matroska"},
	{"webm", "video/webm"},
};

static const char *
guess_type(const char *path)
{
	const char *end = path + strcspn(path, "?#");
	const char *dot = NULL;

	for (const char *c = path; c < end; c++)
	{
		if (*c == '.')
			dot = c + 1;
		else if (*c == '/')
			dot = NULL;
	}
	for (int i = 0; dot && i < (int) lengthof(mime_types); i++)
		if (strlen(mime_types[i].ext) == (size_t) (end - dot) &&
			pg_strncasecmp(dot, mime_types[i].ext, end - dot) == 0)
			return mime_types[i].type;
	return "application/octet-stream";
}

bool
mi_file_is(MiFile *file, const char *major)
{
	return pg_strncasecmp(file->content_type, major, strlen(major)) == 0;
}

bool
mi_file_is_pdf(MiFile *file)
{
	return pg_strcasecmp(file->content_type, "application/pdf") == 0;
}

bool
mi_file_is_text(MiFile *file)
{
	return file->url == NULL &&
		(mi_file_is(file, "text/") || mi_file_is(file, "application/json") ||
		 mi_file_is(file, "application/xml"));
}

char *
mi_file_name(MiFile *file)
{
	const char *path = file->path ? file->path : file->url;
	const char *slash;

	if (path == NULL)
	{
		/* Some APIs choose a decoder by file extension */
		for (int i = 0; i < (int) lengthof(mime_types); i++)
			if (pg_strcasecmp(mime_types[i].type, file->content_type) == 0)
				return psprintf("file.%s", mime_types[i].ext);
		return pstrdup("file");
	}
	slash = strrchr(path, '/');
	return pstrdup(slash ? slash + 1 : path);
}

/*
 * Absolute path of a staged file. realpath() resolves symbolic links, and the
 * result must still be inside the stage directory.
 */
static char *
resolve_path(const char *stage, const char *path, int errcode_missing)
{
	char	   *root;
	char	   *full;
	char	   *joined;
	bool		inside;
	const char *name;

	if (mi_blank(mi_stage_dir))
		ereport(ERROR,
				(errcode(ERRCODE_MI_CONFIG),
				 errmsg("file stages are disabled"),
				 errhint("Set mi.stage_dir as a superuser.")));

	name = stage[0] == '@' ? stage + 1 : stage;
	if (*name == '\0' ||
		name[strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")] != '\0')
		ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("invalid stage name \"%s\"", stage)));

	root = realpath(mi_stage_dir, NULL);
	if (root == NULL)
		ereport(ERROR,
				(errcode(ERRCODE_MI_CONFIG),
				 errmsg("the directory named by mi.stage_dir is not accessible: %m")));
	joined = psprintf("%s/%s", root, name);
	free(root);

	full = realpath(psprintf("%s/%s", joined, path), NULL);
	if (full != NULL)
	{
		char	   *copy = pstrdup(full);

		free(full);
		full = copy;
	}
	inside = full != NULL && strncmp(full, joined, strlen(joined)) == 0 &&
		full[strlen(joined)] == '/';

	/* The same message in both cases: do not reveal what exists outside. */
	if (!inside)
		ereport(ERROR,
				(errcode(errcode_missing),
				 errmsg("file \"@%s/%s\" was not found", name, path)));
	return full;
}

/* Contents of a file, limited by mi.max_file_size */
char *
mi_file_bytes(MiFile *file, size_t *len)
{
	size_t		limit = (size_t) mi_max_file_kb * 1024;
	char	   *data;

	if (file->content != NULL)
	{
		*len = VARSIZE_ANY_EXHDR(file->content);
		data = VARDATA_ANY(file->content);
	}
	else if (file->url != NULL)
		ereport(ERROR,
				(errcode(ERRCODE_MI_FILE),
				 errmsg("a file given by URL cannot be used here"),
				 errdetail("The database server does not download files."),
				 errhint("Load it into a bytea or a stage and use to_file().")));
	else if (file->stage == NULL || file->path == NULL)
		ereport(ERROR,
				(errcode(ERRCODE_MI_FILE),
				 errmsg("the file value has no content, stage path or URL")));
	else
	{
		char	   *path = resolve_path(file->stage, file->path, ERRCODE_MI_FILE);
		FILE	   *fp = AllocateFile(path, PG_BINARY_R);
		struct stat st;

		if (fp == NULL || fstat(fileno(fp), &st) != 0 || !S_ISREG(st.st_mode))
		{
			if (fp)
				FreeFile(fp);
			ereport(ERROR,
					(errcode(ERRCODE_MI_FILE),
					 errmsg("file \"%s/%s\" cannot be read", file->stage, file->path)));
		}
		*len = st.st_size;
		data = NULL;
		if (*len > 0 && *len <= limit)
		{
			data = palloc_extended(*len, MCXT_ALLOC_HUGE | MCXT_ALLOC_NO_OOM);
			if (data == NULL || fread(data, 1, *len, fp) != *len)
			{
				FreeFile(fp);
				ereport(ERROR,
						(errcode(ERRCODE_MI_FILE),
						 errmsg("file \"%s/%s\" cannot be read", file->stage, file->path)));
			}
		}
		FreeFile(fp);
	}
	if (*len == 0)
		ereport(ERROR, (errcode(ERRCODE_MI_FILE), errmsg("the file is empty")));
	if (*len > limit)
		ereport(ERROR,
				(errcode(ERRCODE_MI_FILE),
				 errmsg("the file has %zu bytes, more than mi.max_file_size allows", *len)));
	return data;
}

char *
mi_file_base64(MiFile *file)
{
	size_t		len;
	char	   *data = mi_file_bytes(file, &len);
	int			cap = pg_b64_enc_len((int) len);
	char	   *out = palloc(cap + 1);
	int			n;

#if PG_VERSION_NUM >= 180000
	n = pg_b64_encode((const uint8 *) data, (int) len, out, cap);
#else
	n = pg_b64_encode(data, (int) len, out, cap);
#endif
	if (n < 0)
		elog(ERROR, "base64 encoding failed");
	out[n] = '\0';
	return out;
}

/* Contents of a UTF-8 text file in the database encoding */
char *
mi_file_text(MiFile *file)
{
	size_t		len;
	char	   *data = mi_file_bytes(file, &len);

	if (len >= 3 && memcmp(data, "\xEF\xBB\xBF", 3) == 0)
	{
		data += 3;				/* byte order mark */
		len -= 3;
	}
	data = pnstrdup(data, len);
	if (strlen(data) != len || !pg_verify_mbstr(PG_UTF8, data, (int) len, true))
		ereport(ERROR,
				(errcode(ERRCODE_MI_FILE),
				 errmsg("the file is declared as text but is not valid UTF-8")));
	return pg_any_to_server(data, (int) len, PG_UTF8);
}

/* ---- Conversions between mi_file and MiFile */

static char *
text_att(HeapTupleHeader tup, const char *name)
{
	bool		isnull;
	Datum		d = GetAttributeByName(tup, name, &isnull);

	return isnull ? NULL : TextDatumGetCString(d);
}

static void
check_file(MiFile *f)
{
	if (f->content_type == NULL)
		f->content_type = pstrdup(guess_type(f->path ? f->path : f->url ? f->url : ""));
	if (f->url != NULL && pg_strncasecmp(f->url, "https://", 8) != 0 &&
		pg_strncasecmp(f->url, "http://", 7) != 0)
		ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("invalid file URL \"%s\"", f->url)));
}

MiFile *
mi_file_from_datum(Datum d)
{
	HeapTupleHeader tup = DatumGetHeapTupleHeader(d);
	MiFile	   *f = palloc0(sizeof(MiFile));
	bool		isnull;
	Datum		content;

	f->stage = text_att(tup, "stage");
	f->path = text_att(tup, "relative_path");
	f->url = text_att(tup, "url");
	f->content_type = text_att(tup, "content_type");
	content = GetAttributeByName(tup, "content", &isnull);
	if (!isnull)
		f->content = DatumGetByteaPP(content);
	check_file(f);
	return f;
}

/* Files inside prompt objects are stored as {"mi_file": {...}}. */
bool
mi_json_is_file(JsonbValue *v)
{
	JsonbContainer *obj = mi_json_obj(v);

	return obj != NULL && JsonContainerSize(obj) == 1 &&
		mi_json_obj(mi_json_get(obj, "mi_file")) != NULL;
}

void
mi_file_to_json(StringInfo out, MiFile *f)
{
	appendStringInfoString(out, "{\"mi_file\": {\"content_type\": ");
	mi_json_string(out, f->content_type);
	if (f->content != NULL)
		appendStringInfo(out, ", \"content\": \"%s\"", mi_file_base64(f));
	else if (f->url != NULL)
	{
		appendStringInfoString(out, ", \"url\": ");
		mi_json_string(out, f->url);
	}
	else
	{
		appendStringInfoString(out, ", \"stage\": ");
		mi_json_string(out, f->stage ? f->stage : "");
		appendStringInfoString(out, ", \"relative_path\": ");
		mi_json_string(out, f->path ? f->path : "");
	}
	appendStringInfoString(out, "}}");
}

MiFile *
mi_file_from_json(JsonbContainer *wrapper)
{
	JsonbContainer *obj = mi_json_obj(mi_json_get(wrapper, "mi_file"));
	MiFile	   *f = palloc0(sizeof(MiFile));
	char	   *b64 = mi_json_get_str(obj, "content");

	f->stage = mi_json_get_str(obj, "stage");
	f->path = mi_json_get_str(obj, "relative_path");
	f->url = mi_json_get_str(obj, "url");
	f->content_type = mi_json_get_str(obj, "content_type");
	if (b64 != NULL)
	{
		int			cap = pg_b64_dec_len((int) strlen(b64));
		int			n;

		f->content = palloc(cap + VARHDRSZ);
#if PG_VERSION_NUM >= 180000
		n = pg_b64_decode(b64, (int) strlen(b64), (uint8 *) VARDATA(f->content), cap);
#else
		n = pg_b64_decode(b64, (int) strlen(b64), VARDATA(f->content), cap);
#endif
		if (n < 0)
			ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("the file in the prompt object is not valid base64")));
		SET_VARSIZE(f->content, n + VARHDRSZ);
	}
	check_file(f);
	return f;
}

/* ---- to_file() */

static Datum
make_file(FunctionCallInfo fcinfo, MiFile *f, int64 size, const char *etag,
		  Datum modified, bool has_modified)
{
	TupleDesc	desc;
	Datum		values[FILE_ATTS];
	bool		nulls[FILE_ATTS];

	check_file(f);
	if (get_call_result_type(fcinfo, NULL, &desc) != TYPEFUNC_COMPOSITE)
		elog(ERROR, "return type must be a row type");
	desc = BlessTupleDesc(desc);

	memset(values, 0, sizeof(values));
	memset(nulls, true, sizeof(nulls));
#define SET_TEXT(i, s) \
	if (s) { values[i] = CStringGetTextDatum(s); nulls[i] = false; }
	SET_TEXT(0, f->stage);
	SET_TEXT(1, f->path);
	SET_TEXT(2, f->url);
	SET_TEXT(3, f->content_type);
	if (size >= 0)
	{
		values[4] = Int64GetDatum(size);
		nulls[4] = false;
	}
	SET_TEXT(5, etag);
	if (has_modified)
	{
		values[6] = modified;
		nulls[6] = false;
	}
	if (f->content)
	{
		values[7] = PointerGetDatum(f->content);
		nulls[7] = false;
	}
	return HeapTupleGetDatum(heap_form_tuple(desc, values, nulls));
}

static Datum
staged_file(FunctionCallInfo fcinfo, const char *stage, const char *path)
{
	MiFile	   *f = palloc0(sizeof(MiFile));
	struct stat st;
	char	   *full = resolve_path(stage, path, ERRCODE_UNDEFINED_FILE);

	if (stat(full, &st) != 0 || !S_ISREG(st.st_mode))
		ereport(ERROR,
				(errcode(ERRCODE_UNDEFINED_FILE),
				 errmsg("\"%s/%s\" is not a regular file", stage, path)));
	f->stage = stage[0] == '@' ? pstrdup(stage) : psprintf("@%s", stage);
	f->path = pstrdup(path);
	return make_file(fcinfo, f, st.st_size,
					 psprintf("%llx-%llx", (unsigned long long) st.st_mtime,
							  (unsigned long long) st.st_size),
					 TimestampTzGetDatum(time_t_to_timestamptz(st.st_mtime)), true);
}

PG_FUNCTION_INFO_V1(to_file_stage);
Datum
to_file_stage(PG_FUNCTION_ARGS)
{
	return staged_file(fcinfo, mi_arg_text(fcinfo, 0), mi_arg_text(fcinfo, 1));
}

/* to_file('@stage/path') or to_file('https://...') */
PG_FUNCTION_INFO_V1(to_file_url);
Datum
to_file_url(PG_FUNCTION_ARGS)
{
	char	   *url = mi_arg_text(fcinfo, 0);
	MiFile	   *f;

	if (url[0] == '@')
	{
		char	   *slash = strchr(url, '/');

		if (slash == NULL || slash[1] == '\0')
			ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("invalid stage URL \"%s\"", url),
					 errhint("Write @stage/path/to/file.")));
		*slash = '\0';
		return staged_file(fcinfo, url, slash + 1);
	}
	f = palloc0(sizeof(MiFile));
	f->url = url;
	return make_file(fcinfo, f, -1, NULL, (Datum) 0, false);
}

PG_FUNCTION_INFO_V1(to_file_metadata);
Datum
to_file_metadata(PG_FUNCTION_ARGS)
{
	static const char *const required[] = {
		"CONTENT_TYPE", "SIZE", "ETAG", "LAST_MODIFIED", NULL
	};
	Jsonb	   *meta = PG_GETARG_JSONB_P(0);
	JsonbContainer *root = &meta->root;
	MiFile	   *f = palloc0(sizeof(MiFile));
	StringInfoData missing;
	double		size;
	Datum		modified;

	if (!JB_ROOT_IS_OBJECT(meta))
		ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("invalid file metadata: not a JSON object")));
	initStringInfo(&missing);
	for (int i = 0; required[i]; i++)
		if (mi_json_get(root, required[i]) == NULL)
			appendStringInfo(&missing, "%s%s", missing.len ? ", " : "", required[i]);
	if (missing.len > 0)
		ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("invalid file metadata: missing required fields: %s", missing.data)));

	f->stage = mi_json_get_str(root, "STAGE");
	f->path = mi_json_get_str(root, "RELATIVE_PATH");
	f->url = mi_json_get_str(root, "URL");
	f->content_type = mi_json_get_str(root, "CONTENT_TYPE");
	if (!(f->stage && f->path) && f->url == NULL)
		ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("invalid file metadata: must provide STAGE and RELATIVE_PATH, or URL")));
	size = mi_json_num(mi_json_get(root, "SIZE"), -1);
	if (size < 0 || size > 1e15)
		ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("invalid file metadata: SIZE must be a non-negative number")));
	modified = DirectFunctionCall3(timestamptz_in,
								   CStringGetDatum(mi_json_text(mi_json_get(root, "LAST_MODIFIED"))),
								   ObjectIdGetDatum(InvalidOid), Int32GetDatum(-1));
	return make_file(fcinfo, f, (int64) size,
					 mi_json_text(mi_json_get(root, "ETAG")), modified, true);
}

PG_FUNCTION_INFO_V1(to_file_bytea);
Datum
to_file_bytea(PG_FUNCTION_ARGS)
{
	MiFile	   *f = palloc0(sizeof(MiFile));

	f->content = PG_GETARG_BYTEA_PP(0);
	f->content_type = mi_arg_text(fcinfo, 1);
	if (strchr(f->content_type, '/') == NULL)
		ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("invalid content type \"%s\"", f->content_type),
				 errhint("Use a MIME type such as image/png.")));
	return make_file(fcinfo, f, VARSIZE_ANY_EXHDR(f->content),
					 NULL, (Datum) 0, false);
}
