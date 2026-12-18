#!/bin/sh
# Runs once, when the container creates its database. Switches pg_mind on in
# template1 (so every new database has it) and in the main database.
set -e
for db in template1 "$POSTGRES_DB"; do
    psql -v ON_ERROR_STOP=1 --username "$POSTGRES_USER" --dbname "$db" \
        -c 'CREATE EXTENSION IF NOT EXISTS pg_mind;'
done
