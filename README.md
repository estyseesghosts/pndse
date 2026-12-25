# pndse

The shared half of [kohjoh](https://github.com/estyseesghosts/kohjoh)
(HeartGold and SoulSilver) and
[sinjoh](https://github.com/estyseesghosts/sinjoh) (Platinum): the runtime
that lets a decompiled Nintendo DS game run as a native program on the
original Nintendo 3DS. A third port, for Pokémon Black and White, is in
development and unreleased.

It is not an emulator. The game's own C is compiled for the 3DS, and this
engine answers for the hardware the game thinks it has: the geometry engine,
the 2D layers, the sound chip, the second CPU, the card and the save chip.

## What is in it

`src/app`, `src/audio`, `src/cheats`, `src/graphics`, `src/storage` and
`src/diagnostics` are the 3DS side, built with libctru and citro3d;
`src/graphics` includes display capture (`src/graphics/capture`).
`src/runtime` is the DS side. They meet only at `src/runtime/kj_bridge.h`,
because the two sides are compiled with different enum sizes.

`src/compat` builds NitroSDK and NitroSystem for the 3DS. Their sources are
fetched by each port and are not part of this repository.

## Using it from a port

A port keeps a copy of this repository in its `engine` folder, at a recorded
revision. Changes are made here first and then copied over, never the other
way around.

The port describes its game in one place: it defines `kj_port`,
`kj_port_classify_screen` and `kj_layouts_for`. See `src/runtime/kj_port.h`
and `src/runtime/kj_layouts.h`. A port that does not compile
`src/compat/nitro` must instead supply `NitroPort_VramBgView` and
`NitroPort_VramObjView` itself (declared in
`src/compat/nitro/include/nitro_port.h`).

After an engine update, a port has to retrain its link order, or it quietly gets
slower. See [Link order](docs/link-order.md).

## Licence

GPL-3.0, except where a file says otherwise. `PROVENANCE.md` lists where the
imported parts came from. No game data, Nintendo SDK file or built program
belongs in this repository.

## Checks

`python tools/xtask check` runs all of them, here or from a port. See
[Quality checks](docs/quality.md), [Link order](docs/link-order.md) and
[Gen 5 display](docs/gen5-display.md).
