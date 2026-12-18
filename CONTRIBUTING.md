# Contributing

Thank you for helping. For anything larger than a small fix, please open an issue first.

## Workflow

1. **Spec.** Add or change the requirement in
   [specs/001-mi-functions/spec.md](specs/001-mi-functions/spec.md). Large features get their
   own directory, such as `specs/002-…`, with `spec.md`, `plan.md` and `tasks.md`.
2. **Test.** Write assertions in `tests/sql/` whose names start with the requirement ID.
   Cover normal use, failures and edge cases.
3. **Code.** Follow PostgreSQL's C style: tabs, and braces on their own lines. It must compile
   without warnings on PostgreSQL 14 to 18.
4. **Document** user-visible changes in `docs/MANUAL.md` and `CHANGELOG.md`. For a release or a new
   function, also update the website, `docs/index.html`. Show only results you really got.
   Pushing a tag `vX.Y.Z` publishes the Docker image; check that the workflow "Docker image" passed.

Run both checks before you open a pull request:

```bash
make test
make check-trace
```

## Tests

`tests/run_tests.sh` runs `pg_regress` on a temporary server. To run some files only, always
start with `setup`: `REGRESS="setup filter" tests/run_tests.sh`.

When output changes on purpose, look at `tests/out/results/<name>.out`, then copy it to
`tests/expected/`. The runner also fails if an expected file contains `NOT OK`.

`tests/mock_llm.py` describes the directives, such as `<<REPLY text>>`, that make the mock
answer in a certain way.

## Adding a provider

If it speaks the OpenAI protocol, `openai_compatible` already covers it. Otherwise extend
`MiProvider` in `src/pg_mind.h`, the tables in `src/guc.c`, and the request and response mapping
in `src/provider.c`. Then add it to the mock, to `tests/sql/providers.sql` and to the provider
contract.

## Rules for C code

- Row-level failures use the `ERRCODE_MI_*` codes. What a provider or model cannot do uses
  `ERRCODE_FEATURE_NOT_SUPPORTED`, with a hint. Wrong arguments use standard codes.
- Inside `MI_GUARD`, touch only memory and libcurl: no SPI, no locks.
- Never call anything that can `ereport` from a libcurl callback, or while a `curl_slist` or
  `curl_mime` is allocated.

Contributions are accepted under the [PostgreSQL License](LICENSE). Please be respectful; see
the [Code of Conduct](CODE_OF_CONDUCT.md).
