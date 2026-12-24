# Shared message contract

Owned by M5 and reviewed by every module team. It is not a module and not a running
service: it is a document plus the C/C++ code every module uses.
The full specification is in [protocol.md](protocol.md) (version 1.2.0).

```
schemas/contract.json     the contract, machine-readable (fields, enums, ports, timeouts, parameters)
cpp/ultrasonik_contract.h serial frames, C99 / C++11, header only (the boards include it)
c/uc_json.*               JSON reader and writer: no allocation, one pass, canonical output
c/uc_msg.*                JSON message validation and parameter checks
c/uc_files.*              session log, dataset and model file formats and their validators
c/tools/uc_gen.c          build tool: contract.json -> C tables (uc_tables.h / uc_tables.c)
c/tools/uc_validate.c     validator for every module's tests
c/tools/uc_make_vectors.c generates test_vectors/ (run after a contract change)
test_vectors/             known bytes and messages
tests/                    T5.1: C, C++ and C99 checked against the same vectors
```

`contract.json` stays the single source of truth: at build time `uc_gen` turns it into constant
C tables, so programs never parse the schema at run time and the tables cannot drift from it.

## Use it

C / C++ firmware: add `shared/contract/cpp` to the include path and `#include "ultrasonik_contract.h"`.

C / C++ programs on the computer: link the CMake target `ultrasonik_contract`:

```c
#include "uc_msg.h"
uj_tok toks[UC_MAX_TOKENS];
uj_doc doc;
char reason[UC_PROBLEM_LEN];
if (uc_decode(&doc, datagram, n, toks, UC_MAX_TOKENS, reason, sizeof reason)) { ... }
```

Validator for your own tests (session logs, datasets, model files, single messages, raw serial bytes):

```
build/shared/contract/uc_validate path/to/file.jsonl path/to/dataset.csv
```

## Test (T5.1, Windows and Linux)

From the repository root: `cmake --workflow --preset default` (the contract tests are part of
it). After a contract change: `build/shared/contract/uc_make_vectors shared/contract/test_vectors .`,
then commit the new vectors.
