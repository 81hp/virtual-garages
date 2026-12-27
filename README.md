<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="logo/logo-dark-bg.png">
    <img src="logo/logo-light-bg.png" alt="Virtual Garages" width="620">
  </picture>
</p>

Six garages to buy in GTA VI, good for 20 extra car spots. You buy them in a **Garages** app on the in-game phone, and they work without a building: register a car as usual and it takes up one of the extra spots.

A VISE plugin (`.asi`) with a phone-kit app, for GTA VI build 1.0.2.1. Version 1.0.0, by 81hp_.

## The garages

| Garage | Car spots | Price |
|---|---|---|
| Little Havana Lock-Up | 2 | $75,000 |
| Washington Beach Lock-Up | 2 | $75,000 |
| Port Gellhorn Storage Unit | 3 | $160,000 |
| Ambrosia Storage Unit | 3 | $160,000 |
| Vice Port Warehouse | 5 | $450,000 |
| Grassrivers Warehouse | 5 | $450,000 |

Names, spots and prices can be changed in `virtual-garages.ini`.

## How it works

- The garages are the game's own kind of property, so the game counts their spots itself, for Jason and Lucia together.
- There is no place to drive to. ScooterBros delivers the cars kept in them.
- You pay from the bank. If the game doesn't hand over the garage, the money goes back.
- On another game build the plugin places no hooks and the garages stay off.

## Before you install: this one changes your save

**A garage you buy is written into your save.** If you own one and then save the game without the mod (removed, or `enabled = false`), that save loses the garage and the cars in it. So:

- Back up your saves first.
- To stop using the shop, set `shop = false`. Garages you own keep working.
- Only remove the mod, or set `enabled = false`, for a save that owns none of these garages.
- Be careful with mods that add their own items to the weapon wheel (possible in newer VISE versions). They change the same game lists, and if one gets there first, the garages stay off for that session. If a garage you own is missing in the app, **don't save**: quit and take the other mod out.

## Requirements

- Windows 10 or 11, 64-bit.
- GTA VI, game build **1.0.2.1**.
- [VISE](https://github.com/letilav0/VISE). Built against 0.8.0 (plugin ABI 1.8); also runs on 1.1.0, see [What was tested](#what-was-tested).
- [phone-kit](https://github.com/dazacode/phone-kit) for the Garages app. Used with 0.3.0.

## Installation

Download `virtual-garages-1.0.0.zip` from the [latest release](https://github.com/81hp/virtual-garages/releases/latest). It has the same layout as the game folder:

```
bin\plugins\virtual-garages.asi
bin\plugins\virtual-garages.ini
bin\scripts\phone_kit\apps\garages\
```

1. Install VISE and phone-kit.
2. Copy the ZIP's `bin` folder into the folder that holds your game's `bin` folder.
3. Start the game, load your save and open **Garages** on the phone.

## Settings

`virtual-garages.ini` sits next to the `.asi` and is read when the game starts.

| Setting | Default | Meaning |
|---|---|---|
| `shop` | `true` | `false` = nothing more is sold. Garages you own keep working. |
| `enabled` | `true` | `false` = the garages aren't added to the game at all. See the warning above. |
| `name`, `spots`, `price` | see the table | Per garage. 1 to 10 spots. Don't reorder the garages: a save remembers them by number. |

A garage never gets fewer spots than it was bought with, so no stored car loses its place. The mod keeps that in `virtual-garages-bought.txt`, next to the `.asi`. The log is `logs\virtual-garages.txt`, in the folder that holds `bin`.

## What was tested

- In game, on build 1.0.2.1 with VISE 0.8.0 and phone-kit 0.3.0: two garages were bought, and the first was still owned after several restarts.
- In game with VISE 1.1.0: both garages loaded as owned and all six were listed. Buying one on 1.1.0 was not tried yet.
- Both were VISE builds with some local changes. The unmodified VISE 1.1.0 core was only tried offline: it loads the plugin and places its hooks.
- Not tried in game: the other four garages and other VISE versions.
- Offline: `tests/` loads the real `.asi` with a fake VISE and a fake game and goes through 29 situations, such as failed purchases, refunds and a save loaded halfway through a purchase.

## Building from source

Needs Visual Studio 2022 or 2026 (C++ desktop workload), CMake 3.24+, Python 3 for the ZIP, and the VISE SDK headers.

```
git clone https://github.com/letilav0/VISE.git
git -C VISE checkout v0.8.0
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DVISE_SDK_INCLUDE_DIR=VISE/sdk/include
cmake --build build --config Release
build\Release\rules_test.exe
build\Release\mod_harness.exe build\Release\virtual-garages.asi %TEMP%\virtual-garages-test normal
python tools\package.py
```

Use `-G "Visual Studio 18 2026"` for VS 2026. The other test modes are listed at the top of `tests/mod_harness.cpp`. The harness empties the test folder you give it, so point it at a new one.

## Credits and license

The way properties are added to the game comes from [ViceGarage](https://github.com/vicegarage/vicegarage)'s published research (MIT). This is a separate implementation of it.

MIT license, see `LICENSE`. Third-party licenses are in `THIRD-PARTY-NOTICES.txt`.

## Disclaimer

Not affiliated with or endorsed by Rockstar Games, Take-Two Interactive or VISE. For single player only. Use at your own risk and keep a backup of your saves.
