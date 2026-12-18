/*
 * http.c - HTTP transport on libcurl
 *
 * No PostgreSQL function that can throw is called while libcurl is on the
 * stack (plan.md, D2).
 */
#include "pg_mind.h"

#include <curl/curl.h>

#include "mb/pg_wchar.h"
#include "miscadmin.h"
#include "storage/latch.h"
#include "utils/memutils.h"
#include "utils/timestamp.h"
#include "utils/wait_event.h"

#define MAX_RESPONSE_BYTES ((size_t) 256 * 1024 * 1024)
#define MAX_RETRY_WAIT_MS 60000L

typedef struct Body
{
	char	   *data;			/* malloc'd: palloc could throw */
	size_t		len;
	size_t		cap;
	bool		too_big;
} Body;

static CURL *curl = NULL;		/* one per backend, for keep-alive */

static size_t
write_cb(char *ptr, size_t size, size_t nmemb, void *arg)
{
	Body	   *buf = arg;
	size_t		n = size * nmemb;

	if (buf->len + n > MAX_RESPONSE_BYTES)
	{
		buf->too_big = true;
		return 0;
	}
	if (buf->len + n + 1 > buf->cap)
	{
		size_t		cap = Max(buf->cap * 2, buf->len + n + 1);
		char	   *data = realloc(buf->data, cap);

		if (data == NULL)
			return 0;
		buf->data = data;
		buf->cap = cap;
	}
	memcpy(buf->data + buf->len, ptr, n);
	buf->len += n;
	buf->data[buf->len] = '\0';
	return n;
}

/* Returning non-zero aborts the transfer. */
static int
progress_cb(void *arg, curl_off_t dltotal, curl_off_t dlnow,
			curl_off_t ultotal, curl_off_t ulnow)
{
	return (InterruptPending && (QueryCancelPending || ProcDiePending)) ? 1 : 0;
}

static bool
retryable(long status)
{
	return status == 408 || status == 409 || status == 429 || status >= 500;
}

static bool
contains(const char *s, const char *what)
{
	size_t		len = strlen(what);

	for (; *s; s++)
		if (pg_strncasecmp(s, what, len) == 0)
			return true;
	return false;
}

/*
 * Does this error say that the server or the loaded model cannot do what was
 * asked? There is no common code for it, so known wordings are compared. They
 * are narrow on purpose: a complaint about one row's data, such as a broken
 * image, must not match. The sources are in contracts/providers.md.
 */
static bool
unsupported(long status, const char *body)
{
	static const char *const wordings[] = {
		"not_supported_error",
		"does not support embeddings",
		"pooling type 'none'",
		"does not support image input",
		"does not support audio input",
		"image input is not supported",
		"audio input is not supported",
		"unsupported content[].type",
		"missing data required for image input",
		"image_url is only supported by certain models",
		"input modality is not enabled",
		"is not a multimodal model",
	};

	if (status == 501)
		return true;
	if (status >= 400)
		for (int i = 0; i < lengthof(wordings); i++)
			if (contains(body, wordings[i]))
				return true;
	return false;
}

/* Collect headers as plain strings first, so that nothing leaks on error. */
static List *
build_headers(MiProvider provider, bool json)
{
	List	   *headers = NIL;
	const char *key = mi_api_key(provider);

	if (json)
		headers = lappend(headers, "Content-Type: application/json");
	headers = lappend(headers, "Accept: application/json");
	headers = lappend(headers, "Expect:");

	if (provider == MI_ANTHROPIC)
	{
		headers = lappend(headers, psprintf("x-api-key: %s", key));
		headers = lappend(headers, psprintf("anthropic-version: %s",
											mi_anthropic_version));
		if (!mi_blank(mi_anthropic_beta))
			headers = lappend(headers, psprintf("anthropic-beta: %s",
												mi_anthropic_beta));
	}
	else if (provider == MI_GEMINI)
		headers = lappend(headers, psprintf("x-goog-api-key: %s", key));
	else if (key != NULL)
		headers = lappend(headers, psprintf("Authorization: Bearer %s", key));

	if (provider == MI_OPENAI_COMPATIBLE && !mi_blank(mi_extra_headers))
	{
		Jsonb	   *obj = DatumGetJsonbP(mi_jsonb_datum(mi_extra_headers));
		JsonbIterator *it = JsonbIteratorInit(&obj->root);
		JsonbValue	v;

		JsonbIteratorNext(&it, &v, true);
		while (JsonbIteratorNext(&it, &v, true) == WJB_KEY)
		{
			char	   *name = pnstrdup(v.val.string.val, v.val.string.len);
			char	   *line;

			JsonbIteratorNext(&it, &v, true);
			line = psprintf("%s: %s", name, mi_json_text(&v));
			if (strpbrk(line, "\r\n") != NULL)
				ereport(ERROR,
						(errcode(ERRCODE_MI_CONFIG),
						 errmsg("mi.extra_headers must not contain line breaks")));
			headers = lappend(headers, line);
		}
	}
	return headers;
}

/* The provider's own error message, if the body has one */
static char *
error_message(const char *body)
{
	Jsonb	   *volatile jb = NULL;
	MiError    *volatile err = NULL;
	JsonbValue *v;
	char	   *msg = NULL;

	if (!mi_blank(body))
	{
		MI_GUARD(err);
		{
			jb = mi_json_parse(body, "error response");
		}
		MI_GUARD_END(err);
		if (err != NULL)
			jb = NULL;			/* not JSON, so the body itself is the message */
	}
	if (jb != NULL && JB_ROOT_IS_ARRAY(jb))
	{
		/* Gemini sometimes wraps the error in an array */
		v = getIthJsonbValueFromContainer(&jb->root, 0);
		if (mi_json_obj(v) != NULL)
			jb = JsonbValueToJsonb(v);
	}
	if (jb != NULL)
	{
		v = mi_json_get(&jb->root, "error");
		msg = mi_json_obj(v) ? mi_json_get_str(mi_json_obj(v), "message")
			: mi_json_str(v);
		if (msg == NULL)
			msg = mi_json_get_str(&jb->root, "message");
	}
	if (msg == NULL)
		msg = mi_blank(body) ? pstrdup("empty response") : pstrdup(body);
	if (strlen(msg) > 2000)
		msg[pg_mbcliplen(msg, strlen(msg), 2000)] = '\0';
	return msg;
}

static void
wait_before_retry(long ms)
{
	TimestampTz end = GetCurrentTimestamp() + (TimestampTz) ms * 1000;

	for (;;)
	{
		long		left = TimestampDifferenceMilliseconds(GetCurrentTimestamp(), end);

		CHECK_FOR_INTERRUPTS();
		if (left <= 0)
			break;
		(void) WaitLatch(MyLatch, WL_LATCH_SET | WL_TIMEOUT | WL_EXIT_ON_PM_DEATH,
						 left, PG_WAIT_EXTENSION);
		ResetLatch(MyLatch);
	}
}

/* Check the bytes and convert them to the database encoding. */
static char *
to_server_encoding(char *data, size_t len)
{
	MemoryContext cxt = CurrentMemoryContext;
	char	   *volatile result = NULL;

	if (strlen(data) != len || !pg_verify_mbstr(PG_UTF8, data, (int) len, true))
		ereport(ERROR,
				(errcode(ERRCODE_MI_RESPONSE),
				 errmsg("the provider's response is not valid UTF-8 text")));

	/* A character the database encoding lacks must fail only this row */
	PG_TRY();
	{
		result = pg_any_to_server(data, (int) len, PG_UTF8);
	}
	PG_CATCH();
	{
		if (geterrcode() != ERRCODE_UNTRANSLATABLE_CHARACTER)
			PG_RE_THROW();
		MemoryContextSwitchTo(cxt);
		FlushErrorState();
	}
	PG_END_TRY();
	if (result == NULL)
		ereport(ERROR,
				(errcode(ERRCODE_MI_RESPONSE),
				 errmsg("the provider's response has characters that the database encoding lacks")));
	return result;
}

/*
 * POST either a JSON body or a multipart form, and return the body of a
 * successful response. Every other outcome is an error.
 */
char *
mi_http_post(MiProvider provider, const char *path, const char *body, List *form)
{
	const char *base = mi_base_url(provider);
	const char *name = mi_providers[provider].name;
	List	   *headers = build_headers(provider, form == NIL);
	char	   *url;
	char	   *utf8 = NULL;
	size_t		base_len = strlen(base);

	while (base_len > 0 && base[base_len - 1] == '/')
		base_len--;
	url = psprintf("%.*s%s", (int) base_len, base, path);
	if (body != NULL)
		utf8 = pg_server_to_any(body, strlen(body), PG_UTF8);

	if (curl == NULL)
	{
		if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK ||
			(curl = curl_easy_init()) == NULL)
			ereport(ERROR,
					(errcode(ERRCODE_OUT_OF_MEMORY),
					 errmsg("could not initialize libcurl")));
	}

	for (int attempt = 0;; attempt++)
	{
		struct curl_slist *list = NULL;
		curl_mime  *mime = NULL;
		Body		buf = {NULL, 0, 0, false};
		char		errbuf[CURL_ERROR_SIZE] = "";
		CURLcode	rc;
		long		status = 0;
		curl_off_t	retry_after = 0;
		ListCell   *lc;
		char	   *text = NULL;
		char	   *detail = NULL;
		long		wait;

		CHECK_FOR_INTERRUPTS();

		/* From here to the clean-up below, nothing may throw. */
		curl_easy_reset(curl);
		foreach(lc, headers)
			list = curl_slist_append(list, (char *) lfirst(lc));
		curl_easy_setopt(curl, CURLOPT_URL, url);
		curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);
		curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
		curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
#if LIBCURL_VERSION_NUM >= 0x075500
		curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
#else
		curl_easy_setopt(curl, CURLOPT_PROTOCOLS,
						 (long) (CURLPROTO_HTTP | CURLPROTO_HTTPS));
#endif
		curl_easy_setopt(curl, CURLOPT_USERAGENT, "pg_mind/" PG_MIND_VERSION);
		curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, (long) mi_timeout_ms);
		curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS,
						 (long) mi_connect_timeout_ms);
		curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, mi_verify_tls ? 1L : 0L);
		curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, mi_verify_tls ? 2L : 0L);
		curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
		curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buf);
		curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress_cb);
		curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
		curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errbuf);
		if (form != NIL)
		{
			mime = curl_mime_init(curl);
			foreach(lc, form)
			{
				MiFormField *f = lfirst(lc);
				curl_mimepart *part = curl_mime_addpart(mime);

				curl_mime_name(part, f->name);
				if (f->value != NULL)
					curl_mime_data(part, f->value, CURL_ZERO_TERMINATED);
				else
				{
					curl_mime_data(part, f->data, f->len);
					curl_mime_filename(part, f->filename);
					curl_mime_type(part, f->content_type);
				}
			}
			curl_easy_setopt(curl, CURLOPT_MIMEPOST, mime);
		}
		else
		{
			curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE,
							 (curl_off_t) strlen(utf8));
			curl_easy_setopt(curl, CURLOPT_POSTFIELDS, utf8);
		}

		rc = curl_easy_perform(curl);
		if (rc == CURLE_OK)
		{
			curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
			curl_easy_getinfo(curl, CURLINFO_RETRY_AFTER, &retry_after);
		}
		curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, NULL);
		curl_slist_free_all(list);
		curl_mime_free(mime);
		if (rc == CURLE_OK)
			text = palloc_extended(buf.len + 1,
								   MCXT_ALLOC_HUGE | MCXT_ALLOC_NO_OOM);
		if (text != NULL)
		{
			if (buf.len > 0)
				memcpy(text, buf.data, buf.len);
			text[buf.len] = '\0';
		}
		free(buf.data);
		/* Throwing is safe again. */

		CHECK_FOR_INTERRUPTS();
		if (rc == CURLE_OK && text == NULL)
			ereport(ERROR,
					(errcode(ERRCODE_OUT_OF_MEMORY),
					 errmsg("out of memory reading the provider's response")));
		if (buf.too_big)
			ereport(ERROR,
					(errcode(ERRCODE_MI_RESPONSE),
					 errmsg("the response from %s is too large", name)));

		if (rc == CURLE_OK && status >= 200 && status < 300)
			return to_server_encoding(text, buf.len);

		/*
		 * Build the provider's message before ereport() starts: reading it
		 * may catch and flush an error of its own (a body that is not JSON
		 * or not UTF-8), which would also discard a report in progress.
		 */
		if (rc == CURLE_OK)
			detail = error_message(to_server_encoding(text, buf.len));

		if (rc == CURLE_OK && unsupported(status, text))
			ereport(ERROR,
					(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
					 errmsg("%s does not support this request (HTTP %ld): %s",
							name, status, detail),
					 errhint(contains(text, "--embeddings") || contains(text, "pooling type") ?
							 "Start the server with --embeddings and a pooling type, for example --pooling mean." :
							 "Choose another model, or a model of another provider.")));

		/* A timed-out request may have been billed: do not repeat it. */
		if (attempt >= mi_max_retries ||
			(rc == CURLE_OK ? !retryable(status)
			 : rc != CURLE_COULDNT_CONNECT && rc != CURLE_COULDNT_RESOLVE_HOST &&
			 rc != CURLE_GOT_NOTHING && rc != CURLE_RECV_ERROR &&
			 rc != CURLE_SEND_ERROR))
		{
			if (rc != CURLE_OK)
				ereport(ERROR,
						(errcode(ERRCODE_MI_TRANSPORT),
						 errmsg("request to %s failed: %s", name,
								errbuf[0] ? errbuf : curl_easy_strerror(rc))));
			ereport(ERROR,
					(errcode(ERRCODE_MI_HTTP),
					 errmsg("%s returned HTTP %ld: %s", name, status,
							detail ? detail : "no response")));
		}

		wait = (long) mi_retry_backoff_ms << Min(attempt, 10);
		if (retry_after > 0)
			wait = Max(wait, (long) Min(retry_after, MAX_RETRY_WAIT_MS / 1000) * 1000);
		wait_before_retry(Min(wait, MAX_RETRY_WAIT_MS));
	}
}
