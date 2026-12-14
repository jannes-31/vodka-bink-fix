# Changelog

## 1.3.0 (2026-12-15)

First public release.

- The same exception handler as 1.2, the version tested in game.
- `LARP_ARENA_KEEP=4096` is now set only on PCs with more than 16 GB of RAM. On 16 GB or less vodka keeps 64 MB on purpose, and the setting did not prevent the crash on its own.
- Built reproducibly with mingw-w64 by GitHub Actions; the tests run under Wine on every change.

## 1.2 (private test build)

- Pages the mod commits are always read-write. (1.1 copied the protection of a neighbouring page, which can be one of vodka's temporary read-only guards.)
- Confirmed in game: the crash no longer ends the game.

## 1.1 (private test build)

- Commits a zero page for any read by Bink from reserved private memory. (1.0 did so only next to committed memory, which never matched the real crash.)
- Sets `LARP_ARENA_KEEP=4096`.

## 1.0 (private test build)

- First version, for reads just past the end of committed memory.
