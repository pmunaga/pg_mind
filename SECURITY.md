# Security policy

Please do not open a public issue for a vulnerability. Use **Security → Report a
vulnerability** on GitHub. Include the PostgreSQL version, the version of `pg_mind`, and steps to
reproduce the problem. Never include real API keys.

The latest release receives security fixes.

Examples of what we treat as a vulnerability:

- a user without superuser rights can read an API key or redirect requests
- a file outside `mi.stage_dir` can be read
- a provider's response can crash the server or corrupt memory
- a secret appears in a message or log written by the extension

A model giving a wrong or manipulated answer is a known limitation, described in the
[manual](docs/MANUAL.md#security-and-privacy).
