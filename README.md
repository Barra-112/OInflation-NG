OInflation NG - Native SKSE plugin for Skyrim SE/AE
Copyright (C) 2026

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <https://www.gnu.org/licenses/>.

# OInflation NG

Native SKSE inflation for **OStim Standalone** & **SLIF NG (Inflation Framework NG)** for Skyrim SE/AE. Zero ESP, zero custom Papyrus scripts.

## ✨ What Is This Mod?

**OInflation NG** is a modern, native SKSE rewrite of *OInflation* for Skyrim SE/AE, built around **OStim Standalone** and **SLIF NG**. It handles scene indexing in the background and executes game/engine calls safely on the main thread, with real-time configuration via **SKSE Menu Framework** (two-column layout) and an optional interactive **Magelight UI** widget.

## 🧩 Key Features

- **Interactive Magelight UI Widget (Optional):** Built natively in C++ on top of Magelight UI (zero Papyrus required).
  - **Smart Tracking:** Tracks the most recently inflated actor(s) across scene changes or after returning to normal (`0%`), with configurable card counts (`1–6`).
  - **Customizable Readouts:** Shows actor name, inflation level (percentages or descriptive words), active scene status, and remaining deflation time. Includes **One line per body part** (auto-switches to 2 columns with `>8` sliders) and **Sliders per card (0 = all)** (`0–64`).
  - **Full Control & Positioning:** Toggle visibility with `F10`; enter drag-and-resize mode with `F11` (mouse wheel to scale, quick layout/card buttons). *(Avoid binding the hotkey to `PageUp`, as Magelight UI uses it to open its mod list.)*
  - **Menu Integration:** Adjust size, opacity, fade in/out, hotkeys, HUD-hiding behavior, and live preview under **SKSE Menu Framework > OInflation > Widget**.
  - **Lightweight Polling:** When hidden, the widget stops copying settings or polling actors (updating only after ejaculation or save load). When visible, it refreshes every `0.25s`.
- **Batched SLIF NG Updates:** Uses SLIF NG's `morphMultiple` and `inflateMultiple` APIs to send at most two batched calls per actor per update, avoiding major FPS drops during inflation. Disabling **Let SLIF NG glide between sizes** sends each change in a single step, even if SLIF NG's incremental inflation is enabled.
- **No ESP or Custom Papyrus:** Native SKSE plugin (`CommonLibSSE-NG`) communicating with SLIF NG, Lactis, and Magelight UI via their public APIs.
- **Dynamic Morph Lists (Male & Female):** Separate configurable morph/slider profiles in a two-column grid inside SKSE Menu Framework.
- **Optional OviBody Integration (26 Sliders):** One-click installer for `Oviposition_1–6` and `Egg_1–20` on the female profile without duplicates, including:
  - A smart **Add** button that hides once all 26 sliders are present (and reappears if any are removed).
  - A **Global OviBody Slider (0–500%)** to scale max size across all 26 sliders.
  - A **Remove all OviBody sliders** button that leaves other morphs untouched.
- **Progressive Deflation & SLIF NG Sync:** Configurable deflation duration starting only after a scene ends, smooth transitions via SLIF NG, and live synchronization with SLIF NG's query API.
- **Optional Integrations:** Works with **Lacrima**, **Lactis**, and **PPA** (reusing PPA's native fluid check and wash functions without duplicating bulge or penetration effects).

## 🚀 Installation & Updating

1. Install all required dependencies (plus **Magelight UI v1.9.2+** and **Visual C++ Redistributable 2015–2022 x64** if using the on-screen widget).
2. Install **OInflation NG** with your mod manager (MO2 / Vortex), verifying both `SKSE/Plugins/OInflationNG.dll` and the `Magelight` folder are present.
3. **If updating from v1.0.3 or older:** Delete the old `PrismaUI\views\OInflation` folder from your mod directory.
4. Launch the game and configure morphs, widget layout, and settings in the **SKSE Menu Framework** overlay.

> **Performance tip:** If you notice FPS drops during inflation, try setting **Let SLIF NG glide between sizes** to Off, **Cum spurts** to `1–3`, **Shrink every (seconds)** to `30` or higher, and keep only the sliders that make a noticeable visual difference.

## 📌 Requirements

- [SKSE64](https://skse.silverlock.org/)
- [Address Library for SKSE Plugins](https://www.nexusmods.com/skyrimspecialedition/mods/32444)
- **OStim Standalone**
- **SLIF NG (Inflation Framework NG)**
- **SKSE Menu Framework**

*Optional integrations & widget:* **Magelight UI (v1.9.2 or newer)** + **Visual C++ Redistributable 2015–2022 (x64)** (required for the interactive widget), **Lacrima**, **Lactis**, **PPA**.

## 🔗 Source Code & Presets

- **CBBE 3BA Morphs:** https://pastebin.com/KcsR3dX8
- **Himbo Morphs:** https://pastebin.com/2k4PSjdJ

## 🤖 Credits & Notes

- Built with `CommonLibSSE-NG` / `ClibDT` for modern Skyrim SE/AE setups.
- Thanks to the authors of OStim Standalone, OInflation, SLIF NG, Magelight UI, SKSE Menu Framework, Lacrima, Lactis, and PPA.
