# SH2 Remake Ending Tracker

Lightweight, single-file, read-only native C++20 tracker for Silent Hill 2 Remake (UE5 GVAS `.sav`) ending points.

- **Download (Windows x64 `.exe`):** [GitHub Releases](https://github.com/cheria18/sh2-remake-ending-tracker/releases) | [Nexus Mods](https://www.nexusmods.com/silenthill2/mods/490)
- **Legacy Python/PyQt6 version:** archived on the [`python-v1`](https://github.com/cheria18/sh2-remake-ending-tracker/tree/python-v1) branch.

<img width="2742" height="1472" alt="title" src="https://github.com/user-attachments/assets/b54f0f17-31b6-4b8c-889c-5ae3d24e35a1" />

## Quick Start
1. Download `SH2EndingTracker.exe` from [GitHub Releases](https://github.com/cheria18/sh2-remake-ending-tracker/releases) or [Nexus Mods](https://www.nexusmods.com/silenthill2/mods/490) (~470 KB, single executable, no external DLLs — uses the standard x64 Microsoft Visual C++ Redistributable already installed by Steam with Silent Hill 2 Remake).
2. Run `SH2EndingTracker.exe` (or pass a save path as a command-line argument: `SH2EndingTracker.exe path\to\file.sav`).

## Usage
- **Open .sav…**, **Browse Folder…**, drag & drop a `.sav` file onto the window, or click **Quick-browse latest** (scans `%LOCALAPPDATA%\SilentHill2\Saved\SaveGames` recursively for the newest `.sav`).
- **Reload** re-reads the current file; **Auto-Watch File** monitors save timestamps without locking the file and automatically refreshes when the game writes a new save.
- **Strictly Read-Only:** saves are opened exclusively with Win32 `GENERIC_READ` and full sharing flags (`FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE`); nothing is ever modified or locked.
- Missing fields show as *Not Triggered / Default*. Property names with UE suffixes (`Name_12_<GUID>`) are matched.
- **Raw Inspector / Debug** shows the header, fallback-scanner hits (offset, decoded type/value, hex context) and a filterable list of every string/property, for mapping unknown enum names.

## Build from Source (Windows x64 / MSVC)
Requires Visual Studio 2022 (or Build Tools for Visual Studio 2022) with the **Desktop development with C++** workload. Zero third-party libraries are required.

```bat
:: Open "x64 Native Tools Command Prompt for VS 2022" in the repository root
cpp\build_cpp.bat
```

Output:
- `cpp\build\release\SH2EndingTracker.exe` — compiled with MSVC `/std:c++20 /O2 /MD /guard:cf` (`/SUBSYSTEM:WINDOWS`, `/DYNAMICBASE`, `/NXCOMPAT`, `/HIGHENTROPYVA`, no packers).
- `cpp\build\release\SH2EndingTracker_cpp.zip` — clean single-file release archive.

## Project Structure
- `cpp/src/main.cpp` — Win32 entry point and DPI awareness
- `cpp/src/parser.hpp`, `cpp/src/parser.cpp` — bounds-checked GVAS parser, built-in DEFLATE/zlib/gzip inflate, and fallback scanner
- `cpp/src/scoring.hpp`, `cpp/src/scoring.cpp` — 20-factor ending rules engine and NG+ tie-breaker logic
- `cpp/src/gui.hpp`, `cpp/src/gui.cpp` — native Win32 + Direct2D + DirectWrite dark UI
- `cpp/src/resources.rc`, `cpp/src/resource.h` — embedded `icon.ico` and PE version metadata
- `cpp/src/test_parity.cpp` — CLI runner for differential verification against the Python reference implementation
- `cpp/build_cpp.bat` — reproducible MSVC build script

## Real-save format (verified on `SaveGameData_*.sav`)
- Slot saves: custom header (slot type, save-point name, playtime) + `YDBx` + u32 compressed size + u32 uncompressed size + **zlib** stream containing a UE 5.1 GVAS.
- Property names like `PlaythroughKilledEnemies` are **not** stored. Factors live in `EndingsComponent` as 21 ordered `Value` slots. Enum slots self-identify (`ESH<Factor>EndingFactorValue::X`); bool/int/float slots are mapped by position in `SLOT_MAP` (`cpp/src/parser.cpp`), all confirmed against UE4SS declaration order and real save diffs:
  - **Enum slots**: 1 (`WoodsideCoinPuzzle`), 5 (`PrisonGallowPuzzle`), 6 (`HotelOWMirrorPuzzle`), 7 (`HotelFWPyramidHeadBossAftermath`), 14 (`PyramidHeadBossFightOutcome`).
  - **Bool/Int/Float slots**: 2 (`CityOWNeelysBarMessage`), 3 (`PlaythroughStompedDeadEnemies`), 4 (`AngelasKnifeInvestigation`), 8 (`HotelFWListenedSickbedConversation`), 9 (`WestCityFWInteractedAllAtHeavensNight`), 10 (`WestCityFWMariaRedirectionsComments`), 11 (`WestCityFWMariaInteractions`), 12 (`HospitalFWLyingMariaInteractions`), 13 (`LabyrinthMariaRooms`), 15 (`HotelFWKilledAllDefenselessEnemies`), 16 (`PlaythroughKilledEnemies`), 17 (`MaryItemsInvestigation`), 18 (`PlaythroughMariaReceivedDamage`), 19 (`PlaythroughHealingExcess`), 20 (`PlaythroughBadHealth`).
- Seen endings come from `UcaSave.sav` and/or `PersistentData.sav` in the same folder (read-only).