# vodka-bink-fix

A small mod for [vodka](https://github.com/skuza-oss/vodka) that stops one crash in GTA VI. The crash happens in the game's Bink video decoder, and vodka reports it as:

> Crash (0xC0000005 inside game code): Check that your Windows pagefile is System Managed (at least 2x RAM) and verify your game .rpf files are not corrupted.

The pagefile and the game files are not the cause of this one, so changing them does not help. In the case this mod was made for, the game crashed at the same moment of the same cutscene every time, whatever the settings ([vodka issue #1816](https://github.com/skuza-oss/vodka/issues/1816)).

This is not an official vodka project.

## Is it this crash?

In the vodka launcher, open **Logs**, then **Open Logs Folder**, and open `launcher.log`. Search it for `0xc0000005`. It is this crash if the line names `larp-image-cb71456919aada87.dll+0x14f88` and ends in `reserved, never committed`:

```
larp: unhandled exception 0xc0000005 at larp-image-cb71456919aada87.dll+0x14f88 (read 0x17eb0a1090: reserved, never committed)
```

The address after `read` is different every time. `larp-image-cb71456919aada87.dll` is vodka's copy of the game's `Bink2Scarlett.dll`. If your crash names other code, this mod does not change anything for it.

## Install

1. Download `vodka-bink-fix-v1.3.0.zip` from [Releases](https://github.com/jannes-31/vodka-bink-fix/releases/latest) and open it.
2. In the vodka launcher, open **Mods** and then the **Mods folder** (the `mods` folder next to `vodka.exe`).
3. Copy `vodka-bink-fix.dll` into it. It shows up in the list, switched on. **Native mods** must be on too.
4. Play as usual.

After the game has started, the mods folder holds `vodka-bink-fix.log`, which begins with `vodka-bink-fix 1.3.0 loaded; acting for Bink only`. Each time the mod steps in, it adds a line ending in `game continues`.

To remove it, switch it off on the launcher's Mods page or delete `vodka-bink-fix.dll` (and its log) from the mods folder.

## What it does

Bink's decoder runs on a thread of its own and reads compressed video from vodka's streaming memory. At the crash it reads a few pages there that are reserved but not committed at that moment. Most likely the game has already handed that block back and vodka has released it, while on the Xbox the memory would still be there. Windows stops the read, and vodka ends the game.

The mod adds an exception handler that steps in only for that case: a read by Bink's own code from a reserved page of private memory. It commits that one 4 KiB page, filled with zeros, and lets Bink carry on. Bink then reads zeros where the missing data was, which at worst shows up as a brief glitch in that video.

- Faults in any other code, or on any other kind of memory, are passed on untouched, and vodka reports them exactly as before.
- Writes are helped only right next to committed memory, or when the page comes back within 250 ms.
- The mod commits at most 4096 pages (16 MiB) per session, then stops stepping in.
- Every action goes to `vodka-bink-fix.log` (up to 200 lines per session).
- It uses only `kernel32.dll`, changes no game files and makes no network connections.

On PCs with more than 16 GB of RAM, the mod also sets `LARP_ARENA_KEEP=4096`. That lets vodka keep up to 4 GB of handed-back streaming memory committed instead of 256 MB. This alone did not prevent the crash in testing, but it was part of the setup the fix was tested with. On PCs with 16 GB or less, vodka keeps only 64 MB on purpose, and the mod leaves that alone. If you set `LARP_ARENA_KEEP` yourself, the mod never changes it.

## Compatibility and testing

Made for vodka 0.7.3 and game version 930.048.020. The mod recognizes Bink by its exported functions (`BinkOpen`, `BinkDoFrame`), not by file name or address, so a different build of Bink is still covered. If a later vodka version fixes the cause, the mod never has to step in and can be removed.

Tested in game with version 1.2 on vodka 0.7.3, Windows 11, 32 GB RAM. 1.3.0 differs only in the 16 GB rule above. Without the mod, the game crashed at the same point every time; with it, the game kept running. The mod stepped in twice in 33 minutes, each time for two separate buffers of three pages.

`tests/run.sh` runs the handler under Wine against a stand-in for Bink, on every change. Given the path to your own copy of vodka's cached `larp-image-cb71456919aada87.dll` (in `%APPDATA%\app.skuza.vodka\cache\images`), it also runs the game's real Bink bit reader into handed-back memory. That file is part of the game, so it is not in this repository.

## Build it yourself

On Ubuntu 24.04 (or WSL) with `gcc-mingw-w64-x86-64` installed:

```
./build.sh
```

The build is reproducible: with the same compiler (the one Ubuntu 24.04 ships), `build/vodka-bink-fix.dll` is byte for byte the same as the release, so you can compare its SHA-256 with `SHA256SUMS.txt` on the release page. The release files are built by [GitHub Actions](.github/workflows/build.yml) from the tagged source.

To run the tests as well, install Wine (`wine64`) and run `tests/run.sh`.

## For vodka developers

Reported in [#1816](https://github.com/skuza-oss/vodka/issues/1816). What the logs show (vodka 0.7.3, game 930.048.020):

- The first fault is a read at `Bink2Scarlett.dll+0x14f88`, the dword refill (`shlx eax, dword ptr [r10], r8d`) in Bink's bit reader at `+0x14f70`. It happens on a thread that runs only Bink code (the stack goes straight from Bink to a `vodka.exe` thread entry). Once the mod commits that page, the decoder reads on into the next pages from `+0x17495` and `+0x17724`. All accesses are reads.
- The address lies in the 16 GiB `MEM_RESERVE` private reservation of the streaming arena (base `0x1700000000` in these sessions, about 3.1 GiB committed at the time). Nothing is committed from the faulting page to the end of the reservation.
- `LARP_ARENA_KEEP=4096` does not prevent it. With zero pages committed where the decoder reads, the game continues.

Our guess is that the game hands the block back while Bink's decoder thread is still reading it, and on the console the memory is still mapped at that point. A fix in vodka could keep such pages committed until the console would unmap them, or give late reads of handed-back arena pages a zero page, as this mod does.

## License

[MIT](LICENSE). Not affiliated with vodka, Rockstar Games or RAD Game Tools. This repository contains no game code.

Maintained by [jannes-31](https://github.com/jannes-31).
