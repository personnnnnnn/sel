# Remove dependencies

- STATUS: OPEN
- PRIORITY: 150
- TAGS:

Currently, sel has as its only dependency `nob.h`.

To make sel as easy to distribute as possible, it should have no dependencies whatsoever.

To accomplish this, `nob.h` should at the very least be embedded into `sel.c`, or, even
better, only the needed functions from `nob.h`.
