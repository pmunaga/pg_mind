# Project constitution

These principles bind every spec, plan and change in this repository.

1. **Spec first.** Behaviour is described in `specs/` with a requirement ID (`FR-…`)
   before it is implemented. A change in behaviour changes the spec in the same
   pull request.
2. **Every requirement is tested.** Each `FR-…` ID is named by at least one test.
   `make check-trace` enforces this in CI.
3. **Tests are hermetic.** The suite runs against a temporary server and a mock
   LLM. It needs no network, no API key and no money.
4. **Provider neutral.** No SQL function may depend on a single vendor. A feature
   a provider lacks fails with a clear message; it is never faked.
5. **Secure by default.** Only a superuser can choose where data is sent or which
   key is used. Keys never appear in `SHOW`, logs or error messages. Execution is
   not granted to `PUBLIC`.
6. **Never trust model output.** Everything a model returns is parsed and checked
   before it becomes a SQL value.
7. **Be a good backend citizen.** Cancels are honoured during network calls, no
   signal tricks, no `longjmp` through libcurl, no leaked handles.
