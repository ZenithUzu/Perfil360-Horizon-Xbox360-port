[Español](README.md)

# Horizon 360 — Perfil360

A homebrew **Xbox 360** port of **Horizon**'s tools (Wemod's profile and save editor), running on the console
itself. Built with [xsdk](https://github.com/xenosworks/xsdk).

> This was **ZenithUzu**'s last port before selling his Xbox 360. If you want to carry it on, go ahead! Below is what
> works, what's missing and how to build it.

## Status

| Tool | Status |
|---|---|
| Horizon-style UI (Office 2010 Silver, original tabs and thumbnails) | ✅ Tested on console |
| Reading profiles, games and achievements (STFS + GPD/XDBF) | ✅ Tested on console |
| Achievement Unlocker | ✅ Tested on console (unlocks; signing may fail, see below) |
| Avatar Award Unlocker | ⚠️ Untested |
| Profile Data Editor (zone, reputation, crown) | ⚠️ Untested |
| Package Manager / Device Explorer (extract and inject same-size files) | ⚠️ Untested |
| Assassin's Creed II editor (money) | ❌ Doesn't find the money yet |
| Horizon's other ~120 tools | Shown greyed out as "coming soon" |

### Safety

Before changing a package the program copies the whole package to `respaldos/` beside the .xex, checks that every
hash matches and, if any doesn't, **writes nothing**. After writing, it rehashes the package and checks it again.

### Signing

It tries to sign with the console's key (`XeKeysConsolePrivateKeySign`, ordinal `0x256`). Under BadUpdate that call
fails, so the package keeps its old signature. It works the same on that console; another console might flag it as
corrupt. Signing with the key horizon-v2 ships is a pending improvement.

## What's missing (ideas for whoever continues)

1. Growing files inside the GPD and the STFS package (new blocks). That unlocks editing texts, creating missing
   settings, Game Adder and injecting files of a different size.
2. Signing with horizon-v2's key (RSA).
3. LZO1X/LZO2A for the Brotherhood, Revelations, III, IV and Rogue editors.
4. Porting more editors from horizon-v2's `PackageEditors/`: they go in `src/games.c`.

## Building

1. Build [xsdk](https://github.com/xenosworks/xsdk) and its toolchain (`tools/toolchain/build.sh`).
2. Add `xboxkrnl.exe  0x256  XeKeysConsolePrivateKeySign` to xsdk's `imports/imports.txt` and rebuild xsdk.
3. If you change the images: `python3 tools/make_assets.py <horizon-v2>/Horizon`.
4. `cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=<xsdk>/cmake/xsdk.cmake && cmake --build build`

Copy `build/perfil360.xex` to the console and launch it from Aurora. Each run writes `perfil360.log` beside the .xex.

## Layout

- `src/main.c`: UI and screens.
- `src/stfs.c`: STFS packages: read, check hashes, write, rehash and sign.
- `src/xdbf.c`: GPDs: titles, achievements, avatar awards and settings.
- `src/games.c`: game editors.
- `src/img.c`, `img.vert`, `img.frag`: drawing the thumbnails.
- `tools/make_assets.py`: builds `assets/atlas.bin` and `src/assets.h` from horizon-v2.

## Credits

- **ZenithUzu (Axel):** idea, testing on his Xbox 360 and project direction.
- **Claude** (Anthropic): wrote the code together with ZenithUzu.
- **unknownv2:** author of Horizon, released into the public domain as [horizon-v2](https://github.com/unknownv2/horizon-v2). The images and ported logic come from there.
- **xenosworks:** [xsdk](https://github.com/xenosworks/xsdk), the homebrew SDK it's built with.
- The STFS and XDBF formats are documented by the community (Free60, Velocity).

Not affiliated with Microsoft, Wemod or Ubisoft. Xbox and Xbox 360 are trademarks of Microsoft. Only edit profiles
and saves while offline from Xbox Live.

## License

Public domain ([Unlicense](LICENSE)), like horizon-v2.
