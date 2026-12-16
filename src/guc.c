/*
 * guc.c - configuration settings
 *
 * Anything that decides where data goes, or which credential is used, is
 * PGC_SUSET. Otherwise a user could point a base URL at their own server and
 * receive the administrator's API key (plan.md, D3).
 */
#include "pg_mind.h"

#include "utils/memutils.h"

const MiProviderInfo mi_providers[MI_NUM_PROVIDERS] = {
	[MI_OPENAI] = {"openai", "https://api.openai.com/v1", "OPENAI_API_KEY", true,
	{"gpt-5-mini", "text-embedding-3-small", "whisper-1"}},
	[MI_ANTHROPIC] = {"anthropic", "https://api.anthropic.com", "ANTHROPIC_API_KEY", true,
	{"claude-opus-5-5", NULL, NULL}},
	[MI_GEMINI] = {"gemini", "https://generativelanguage.googleapis.com/v1beta", "GEMINI_API_KEY", true,
	{"gemini-flash-latest", "gemini-embedding-001", "gemini-flash-latest"}},
	[MI_OLLAMA] = {"ollama", "http://localhost:11434", NULL, false,
	{"llama3.2", "nomic-embed-text", NULL}},
	[MI_LLAMAFILE] = {"llamafile", "http://localhost:8080/v1", NULL, false,
	{"LLaMA_CPP", "LLaMA_CPP", NULL}},
	[MI_OPENAI_COMPATIBLE] = {"openai_compatible", NULL, NULL, false,
	{NULL, NULL, NULL}},
};

static const struct config_enum_entry provider_options[] = {
	{"openai", MI_OPENAI, false},
	{"anthropic", MI_ANTHROPIC, false},
	{"claude", MI_ANTHROPIC, true},
	{"gemini", MI_GEMINI, false},
	{"ollama", MI_OLLAMA, false},
	{"llamafile", MI_LLAMAFILE, false},
	{"openai_compatible", MI_OPENAI_COMPATIBLE, false},
	{NULL, 0, false}
};

static const struct config_enum_entry on_error_options[] = {
	{"null", 0, false},
	{"error", 1, false},
	{NULL, 0, false}
};

static const struct config_enum_entry structured_options[] = {
	{"native", 0, false},
	{"prompt", 1, false},
	{NULL, 0, false}
};

int			mi_provider = MI_OPENAI;
char	   *mi_model_names[3];
char	   *mi_base_urls[MI_NUM_PROVIDERS];
char	   *mi_api_keys[MI_NUM_PROVIDERS];
char	   *mi_anthropic_version;
char	   *mi_anthropic_beta;
char	   *mi_extra_headers;
char	   *mi_extra_body;
char	   *mi_stage_dir;
int			mi_max_tokens;
double		mi_temperature;
int			mi_timeout_ms;
int			mi_connect_timeout_ms;
int			mi_max_retries;
int			mi_retry_backoff_ms;
int			mi_max_file_kb;
int			mi_agg_chunk_chars;
bool		mi_verify_tls;
bool		mi_on_error_raise;
bool		mi_structured_prompt;

static int	on_error;
static int	structured_output;

/* ---- Check hooks */

static bool
check_url(char **newval, void **extra, GucSource source)
{
	const char *s = *newval;

	if (s == NULL || *s == '\0')
		return true;
	if (pg_strncasecmp(s, "http://", 7) != 0 &&
		pg_strncasecmp(s, "https://", 8) != 0)
	{
		GUC_check_errdetail("The URL must start with http:// or https://.");
		return false;
	}
	if (strpbrk(s, " \t\r\n?#") != NULL)
	{
		GUC_check_errdetail("The URL must not contain white space, a query string or a fragment.");
		return false;
	}
	return true;
}

/* Values that end up in an HTTP header must stay on one line. */
static bool
check_header(char **newval, void **extra, GucSource source)
{
	if (*newval == NULL)
		return true;
	for (const char *c = *newval; *c; c++)
	{
		if ((unsigned char) *c < 32 || *c == 127)
		{
			GUC_check_errdetail("The value must not contain control characters.");
			return false;
		}
	}
	return true;
}

/*
 * A cheap syntactic check. Full parsing happens on use: a check hook may run
 * where throwing from the JSON parser is not acceptable.
 */
static bool
check_json_object(char **newval, void **extra, GucSource source)
{
	const char *s = *newval;
	size_t		len;

	if (mi_blank(s))
		return true;
	s += strspn(s, " \t\r\n");
	len = strlen(s);
	while (len > 0 && strchr(" \t\r\n", s[len - 1]) != NULL)
		len--;
	if (s[0] != '{' || s[len - 1] != '}')
	{
		GUC_check_errdetail("The value must be a JSON object.");
		return false;
	}
	return true;
}

static void
assign_on_error(int newval, void *extra)
{
	mi_on_error_raise = (newval == 1);
}

static void
assign_structured(int newval, void *extra)
{
	mi_structured_prompt = (newval == 1);
}

/* ---- Show hooks: GUC show hooks take no argument, so one per provider */

static const char *
mask_key(const char *key)
{
	static char buf[16];
	size_t		len = key ? strlen(key) : 0;

	if (len == 0)
		return "";
	if (len < 12)
		return "********";
	snprintf(buf, sizeof(buf), "********%s", key + len - 4);
	return buf;
}

static const char *
show_secret_headers(void)
{
	return mi_blank(mi_extra_headers) ? "" : "********";
}

#define SHOW_KEY(p) \
	static const char *show_key_##p(void) { return mask_key(mi_api_keys[p]); }
SHOW_KEY(MI_OPENAI)
SHOW_KEY(MI_ANTHROPIC)
SHOW_KEY(MI_GEMINI)
SHOW_KEY(MI_OLLAMA)
SHOW_KEY(MI_LLAMAFILE)
SHOW_KEY(MI_OPENAI_COMPATIBLE)

static const GucShowHook key_show_hooks[MI_NUM_PROVIDERS] = {
	[MI_OPENAI] = show_key_MI_OPENAI,
	[MI_ANTHROPIC] = show_key_MI_ANTHROPIC,
	[MI_GEMINI] = show_key_MI_GEMINI,
	[MI_OLLAMA] = show_key_MI_OLLAMA,
	[MI_LLAMAFILE] = show_key_MI_LLAMAFILE,
	[MI_OPENAI_COMPATIBLE] = show_key_MI_OPENAI_COMPATIBLE,
};

#define SECRET_FLAGS (GUC_SUPERUSER_ONLY | GUC_NOT_IN_SAMPLE)

void
mi_init_gucs(void)
{
	DefineCustomEnumVariable("mi.provider",
							 "LLM provider used when a model name has no provider prefix.",
							 NULL, &mi_provider, MI_OPENAI, provider_options,
							 PGC_USERSET, 0, NULL, NULL, NULL);
	DefineCustomStringVariable("mi.model",
							   "Chat model used by functions that take no model, or an empty one.",
							   "Empty means the provider's default. May be written provider::model.",
							   &mi_model_names[MI_MODEL_CHAT], "",
							   PGC_USERSET, 0, NULL, NULL, NULL);
	DefineCustomStringVariable("mi.embedding_model",
							   "Default embedding model.",
							   "Empty means the provider's default. May be written provider::model.",
							   &mi_model_names[MI_MODEL_EMBEDDING], "",
							   PGC_USERSET, 0, NULL, NULL, NULL);
	DefineCustomStringVariable("mi.transcription_model",
							   "Default transcription model.",
							   "Empty means the provider's default. May be written provider::model.",
							   &mi_model_names[MI_MODEL_TRANSCRIPTION], "",
							   PGC_USERSET, 0, NULL, NULL, NULL);

	for (int p = 0; p < MI_NUM_PROVIDERS; p++)
	{
		const char *name = mi_providers[p].name;

		/* GUC names and descriptions must outlive this call */
		MemoryContext old = MemoryContextSwitchTo(TopMemoryContext);
		char	   *url_name = psprintf("mi.%s_base_url", name);
		char	   *url_desc = psprintf("Base URL of the %s API.", name);
		char	   *key_name = psprintf("mi.%s_api_key", name);
		char	   *key_desc = psprintf("API key for %s.", name);

		MemoryContextSwitchTo(old);

		DefineCustomStringVariable(url_name, url_desc, NULL,
								   &mi_base_urls[p],
								   mi_providers[p].default_url ? mi_providers[p].default_url : "",
								   PGC_SUSET, 0, check_url, NULL, NULL);
		DefineCustomStringVariable(key_name, key_desc,
								   "Shown masked. Falls back to the provider's environment variable.",
								   &mi_api_keys[p], "",
								   PGC_SUSET, SECRET_FLAGS,
								   check_header, NULL, key_show_hooks[p]);
	}

	DefineCustomStringVariable("mi.anthropic_version",
							   "Value of the anthropic-version header.", NULL,
							   &mi_anthropic_version, "2026-10-21",
							   PGC_SUSET, 0, check_header, NULL, NULL);
	DefineCustomStringVariable("mi.anthropic_beta",
							   "Value of the anthropic-beta header; empty sends none.", NULL,
							   &mi_anthropic_beta, "",
							   PGC_SUSET, 0, check_header, NULL, NULL);
	DefineCustomStringVariable("mi.extra_headers",
							   "JSON object of extra HTTP headers for the openai_compatible provider.",
							   NULL, &mi_extra_headers, "",
							   PGC_SUSET, SECRET_FLAGS,
							   check_json_object, NULL, show_secret_headers);
	DefineCustomStringVariable("mi.extra_body",
							   "JSON object merged into the body of every chat request.",
							   NULL, &mi_extra_body, "",
							   PGC_USERSET, 0, check_json_object, NULL, NULL);
	DefineCustomStringVariable("mi.stage_dir",
							   "Directory whose subdirectories are usable as file stages.",
							   "Empty disables stages.",
							   &mi_stage_dir, "",
							   PGC_SUSET, GUC_SUPERUSER_ONLY, NULL, NULL, NULL);

	DefineCustomIntVariable("mi.max_tokens",
							"Maximum output tokens per request; 0 uses the provider's default.",
							NULL, &mi_max_tokens, 0, 0, 1000000,
							PGC_USERSET, 0, NULL, NULL, NULL);
	DefineCustomRealVariable("mi.temperature",
							 "Sampling temperature; -1 does not send one.",
							 "Never sent to Claude, whose current API rejects it.",
							 &mi_temperature, -1.0, -1.0, 2.0,
							 PGC_USERSET, 0, NULL, NULL, NULL);
	DefineCustomIntVariable("mi.timeout_ms",
							"Time limit for one HTTP attempt.",
							NULL, &mi_timeout_ms, 120000, 1, 3600000,
							PGC_USERSET, GUC_UNIT_MS, NULL, NULL, NULL);
	DefineCustomIntVariable("mi.connect_timeout_ms",
							"Time limit for connecting to the provider.",
							NULL, &mi_connect_timeout_ms, 10000, 1, 600000,
							PGC_USERSET, GUC_UNIT_MS, NULL, NULL, NULL);
	DefineCustomIntVariable("mi.max_retries",
							"Retries after a connection failure or a transient HTTP error.",
							NULL, &mi_max_retries, 2, 0, 10,
							PGC_USERSET, 0, NULL, NULL, NULL);
	DefineCustomIntVariable("mi.retry_backoff_ms",
							"Wait before the first retry; doubled for each further retry.",
							NULL, &mi_retry_backoff_ms, 500, 0, 60000,
							PGC_USERSET, GUC_UNIT_MS, NULL, NULL, NULL);
	DefineCustomIntVariable("mi.max_file_size",
							"Largest file that may be sent to a provider.",
							NULL, &mi_max_file_kb, 50 * 1024, 1, 100 * 1024,
							PGC_SUSET, GUC_UNIT_KB, NULL, NULL, NULL);
	DefineCustomIntVariable("mi.agg_chunk_chars",
							"Maximum characters of row data per request in aggregates.",
							"Lower it for local models with a small context window.",
							&mi_agg_chunk_chars, 48000, 100, 10000000,
							PGC_USERSET, 0, NULL, NULL, NULL);
	DefineCustomBoolVariable("mi.verify_tls",
							 "Verify TLS certificates.",
							 NULL, &mi_verify_tls, true,
							 PGC_SUSET, 0, NULL, NULL, NULL);
	DefineCustomEnumVariable("mi.on_error",
							 "Row-level failures return NULL with a warning, or raise an error.",
							 NULL, &on_error, 0, on_error_options,
							 PGC_USERSET, 0, NULL, assign_on_error, NULL);
	DefineCustomEnumVariable("mi.structured_output",
							 "How JSON output is requested.",
							 "Use prompt for servers without JSON-schema support.",
							 &structured_output, 0, structured_options,
							 PGC_USERSET, 0, NULL, assign_structured, NULL);

#if PG_VERSION_NUM >= 150000
	MarkGUCPrefixReserved("mi");
#else
	EmitWarningsOnPlaceholders("mi");
#endif
}

/* API key, or NULL if the provider needs none and none is set */
const char *
mi_api_key(MiProvider p)
{
	const MiProviderInfo *info = &mi_providers[p];
	const char *key = mi_api_keys[p];

	if (!mi_blank(key))
		return key;
	key = info->env_key ? getenv(info->env_key) : NULL;
	if (!mi_blank(key) && strpbrk(key, "\r\n") == NULL)
		return key;
	if (info->key_required)
		ereport(ERROR,
				(errcode(ERRCODE_MI_CONFIG),
				 errmsg("no API key is configured for provider \"%s\"", info->name),
				 errhint("Set mi.%s_api_key as a superuser, or %s in the server's environment.",
						 info->name, info->env_key)));
	return NULL;
}

const char *
mi_base_url(MiProvider p)
{
	if (mi_blank(mi_base_urls[p]))
		ereport(ERROR,
				(errcode(ERRCODE_MI_CONFIG),
				 errmsg("no base URL is configured for provider \"%s\"",
						mi_providers[p].name),
				 errhint("Set mi.%s_base_url as a superuser.",
						 mi_providers[p].name)));
	return mi_base_urls[p];
}
