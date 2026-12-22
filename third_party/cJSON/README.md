# cJSON 1.7.19 (vendored)

Source: cJSON 1.7.19 (MIT license, see `LICENSE`).

Only `cJSON.c`, `cJSON.h`, and `LICENSE` are vendored. The library is compiled
as a small static target (`ada_cjson`) and used by the session metadata scanner
(`src/session_store.c`) to parse JSONL records and the local metadata cache
without pulling additional runtime dependencies.
