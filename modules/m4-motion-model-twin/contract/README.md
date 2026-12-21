# The contract's C library

Reads and checks the messages and files described in `shared/contract/protocol.md`. Written by M5 for
`shared/contract/c` and copied here unchanged (branch `feat/c-rewrite`, commit 478b2a6), so M4 builds
without that branch. Do not edit these files. When `shared/contract/c` is on `main`, delete this folder
and use that one.

The message names and ranges are not copied: `uc_gen.c` reads them from
`shared/contract/schemas/contract.json` during the build.
