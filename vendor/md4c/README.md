# md4c (vendored)

Upstream: <https://github.com/mity/md4c> (master snapshot, 2026-12-02).

Files: `md4c.c`, `md4c.h`, `entity.c`, `entity.h`, `LICENSE.md`.

## Local patch

`md4c.c` checks table continuation after ATX headers, code fences and raw
HTML blocks, as proposed in upstream issue #469. Without this, a block
started immediately after a table (for example `<!-- bench:end -->`) is
consumed as another table row. cmark-gfm ends the table in such cases.
