# Notices

Required Notice: Copyright (c) 2026 mirusu400 (https://github.com/mirusu400/aram-core)

This emulator was written with ARAM's core as its reference. Its sound engine, `core/smaf.c`, is a C port of code from it. ARAM is licensed under the PolyForm Noncommercial License 1.0.0, so this program is too: see `LICENSE.md`. It may be used, changed and shared for noncommercial purposes only.

ARAM's sound engine is itself built on two other projects, so `core/smaf.c` also contains, in modified form, work from:

- **Yamaha SMAF Player**, https://github.com/akustikrausch/yamaha-smaf-player: the SMAF parser, custom voices and ADPCM decoding. Copyright 2026 Akustikrausch (Andreas Wendorf). Apache License 2.0, see `licenses/yamaha-smaf-player.txt`.
- **fmFM**, https://github.com/but80/fmfm: envelope timing, level curves, feedback and waveforms of the FM synthesis. Copyright (c) 2018 but80. MIT License, see `licenses/fmfm.txt`.

The app uses **SDL 3**, https://libsdl.org, zlib licence. Its source is not part of this project, but all the apps except the Linux one contain it.

White Day belongs to its rights holders. Apart from its icon, no part of the game is included.
