# Provenance and licences

pndse is GPL-3.0 (see `LICENSE`). It was split out of
[kohjoh](https://github.com/estyseesghosts/kohjoh), where most of it was
written. History before the split is in that repository.

## Written for kohjoh

`src/app`, `src/audio`, `src/cheats`, `src/diagnostics`, `src/graphics`, `src/runtime` and
`src/storage`, apart from the files named below.

The fixed-point lighting and texture-coordinate formulas in
`src/runtime/kj_g3_shading_internal.h` follow the GBATEK-derived code in
pokeplatinum-3ds's `port_gx3d.c`, cited in `src/runtime/kj_g3.c`.

## Imported

*   `src/compat/nitro`, `src/compat/nitrosystem`, `src/compat/pak` and
    `src/compat/common.mk`: hgss-3ds at `a26c003`, which took them from
    [pokeplatinum-3ds](https://github.com/GabeSud0/pokeplatinum-3ds) at
    `359fbec`. GPL-3.0. The software renderer, its tests and its options were
    removed, and paths were changed.
*   `src/compat/stubs`: hgss-3ds at `a26c003`. GPL-3.0.
*   `src/graphics/g2d/wideart.c`, `src/graphics/g2d/wideart.h` and
    `tools/wideart/pack_wideart.py`:
    [sinjoh](https://github.com/estyseesghosts/sinjoh) at `418dcf4`. GPL-3.0.
*   `src/third_party/lua`: [Lua](https://www.lua.org/) 5.5.1, unmodified. MIT.
    See `src/third_party/README.md`.
*   `tools/nns_inline_symbols.py`: hgss-3ds at `a26c003`. GPL-3.0.

Files under another licence say so in their own header.

## Never in this repository

ROMs, extracted or converted game data, packs, saves, Nintendo SDK files and
built programs.
