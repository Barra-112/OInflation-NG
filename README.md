# OInflation NG

Native SKSE plugin rewrite of **OInflation** for **Skyrim SE/AE**, designed around **OStim Standalone**, **SLIF NG**, and **SKSE Menu Framework**.

## Features

- **Native SKSE Architecture**: No ESP plugin and no custom Papyrus scripts included. External communication with SLIF NG and Lactis uses their public APIs.
- **Thread-Safe Design**: OStim scene indexing runs in the background while all game engine, OStim, SLIF NG, and PPA calls are executed safely on the main thread.
- **Dynamic Morph Profiles**: Independent male and female morph lists presented in a **two-column grid** inside SKSE Menu Framework.
- **OviBody Support (26 Sliders)**:
  - Optional one-click installer for `Oviposition_1`–`Oviposition_6` and `Egg_1`–`Egg_20`.
  - **Smart Button Visibility**: The add button hides automatically once all 26 sliders are present and reappears if any are removed.
  - **Global OviBody Slider (0–500%)**: Sets the `Max size` for all 26 OviBody sliders at once.
  - **Bulk Remove Button**: Removes all OviBody sliders without affecting other female or male morphs.
- **PrismaUI Inflation HUD (optional)**: Native C++/SKSE integration; no iWant Widgets Papyrus consumer scripts, ESP, or Papyrus compilation. Displays actor names, FormIDs, fill percentage, and inflation/deflation phase. Supports multiple actors, per-actor visibility, compact mode, percentage toggle, scaling, draggable position, and fade transitions. The SKSE Menu Framework has a dedicated Widget page for enabling the HUD, changing its display options, auto-show behavior, and quick visibility/position actions. Display preferences are saved in the [Widget] section of OInflation.ini; actor visibility and position are retained by the view. HUD data is read from Engine snapshots; it does not poll SLIF NG.
- **Progressive Deflation & Sync**: Configurable deflation duration starting after a scene ends, smooth transitions via SLIF NG, and synchronization with real SLIF NG values.
- **Optional Integrations**:
  - **Lacrima**
  - **Lactis**
  - **PPA** (uses only `AccuratePenetration_HasFluid` and `AccuratePenetration_WashActor` after deflation; duplicated bulge/penetration/tear logic has been removed).
- **Hardened Persistence & Config**: Robust cosave deserialization (including automatic cleanup of legacy `OInflation Bulge` entries) and strict INI parsing.

## Requirements

- [SKSE64](https://skse.silverlock.org/)
- [Address Library for SKSE Plugins](https://www.nexusmods.com/skyrimspecialedition/mods/32444)
- OStim Standalone
- SLIF NG (Inflation Framework NG)
- SKSE Menu Framework

**Optional:** PrismaUI (for the HUD), Lacrima, Lactis, PPA.

## Building (ClibDT / xmake)

1. Place the source files into your **ClibDT** project's `src/` directory.
2. Ensure `SKSEMenuFramework.h` is present in `src/`.
3. Do not duplicate `SKSEPlugin_Query` or `SKSEPlugin_Version` definitions in `main.cpp` if ClibDT generates them automatically.
4. Build with `xmake` / ClibDT.
5. Install `Data/PrismaUI/views/OInflationNG/index.html` into the game's `Data/PrismaUI/views/OInflationNG/` path (keep the folder structure). Install PrismaUI itself to enable the HUD; without it, OInflation's core inflation system continues to work normally.

## Changelog (Latest)

- Added an optional native **PrismaUI HUD** with multi-actor status cards, FormID identity, per-actor visibility controls, compact/percentage modes, scale and drag positioning. Added a dedicated SKSE Menu Framework Widget page and persistent `[Widget]` INI settings. It consumes read-only snapshots from the existing Engine and never polls SLIF NG.

- Reorganized threading model so all game-facing calls run on the main thread while scene indexing runs in the background.
- Redesigned the Morphs menu in SKSE Menu Framework into a clean **two-column grid**.
- Added optional **OviBody** support (`Oviposition_1–6` and `Egg_1–20`) with a smart auto-hiding Add button, global 0–500% Max size slider, and Remove All button.
- Simplified **PPA** integration to native fluid check & wash (`AccuratePenetration_HasFluid` / `AccuratePenetration_WashActor`), removing duplicated bulge and penetration effects.
- Removed the legacy **Debug** page and added automatic cleanup for old `OInflation Bulge` cosave entries.
- Hardened INI parsing and save-game deserialization against truncated or non-finite values.
