# SH2 Remake Ending Tracker

Read-only tracker for Silent Hill 2 Remake (UE5 GVAS `.sav`) ending points.

- **Download (Windows `.exe`):** [GitHub Releases](https://github.com/cheria18/sh2-remake-ending-tracker/releases) | [Nexus Mods](https://www.nexusmods.com/silenthill2/mods/490)

<img width="2742" height="1472" alt="title" src="https://github.com/user-attachments/assets/b54f0f17-31b6-4b8c-889c-5ae3d24e35a1" />


## Setup (local venv, inside this folder)
```powershell
cd sh2-remake-ending-tracker
python -m venv .venv
.\.venv\Scripts\python -m pip install -r requirements.txt
```

## Run
```powershell
.\.venv\Scripts\python main.py            # optionally: main.py path\to\file.sav
```

## Test
```powershell
.\.venv\Scripts\python -m pytest -q
```

## Usage
- **Open .sav…**, drag & drop a file onto the window, or **Quick-browse latest** (scans `%LOCALAPPDATA%\SilentHill2\Saved\SaveGames` recursively for the newest `.sav`).
- **Reload** re-reads the file; **Auto-Watch File** polls the file every 1.5s and reloads when the game rewrites it.
- Saves are only ever opened with `open(path, 'rb')`; nothing is written to them.
- Missing fields show as *Not Triggered / Default*. Property names with UE suffixes (`Name_12_<GUID>`) are matched.
- **Raw Inspector / Debug** shows the header, fallback-scanner hits (offset, decoded type/value, hex context) and a filterable list of every string/property, for mapping unknown enum names.

## Files
`main.py` entry · `parser.py` GVAS parser + fallback scanner · `scoring.py` rules engine · `ui.py` PyQt6 UI · `tests/`

## Real-save format (verified on SaveGameData_*.sav)
- Slot saves: custom header (slot type, save-point name, playtime) + `YDBx` + u32 compressed size + u32 uncompressed size + **zlib** stream containing a UE 5.1 GVAS.
- Property names like `PlaythroughKilledEnemies` are **not** stored. Factors live in `EndingsComponent` as 21 ordered `Value` slots. Enum slots self-identify (`ESH<Factor>EndingFactorValue::X`); bool/int/float slots are mapped by position in `SLOT_MAP` (`parser.py`), all confirmed against UE4SS declaration order and real save diffs:
  - **Enum slots**: 1 (`WoodsideCoinPuzzle`), 5 (`PrisonGallowPuzzle`), 6 (`HotelOWMirrorPuzzle`), 7 (`HotelFWPyramidHeadBossAftermath`), 14 (`PyramidHeadBossFightOutcome`).
  - **Bool/Int/Float slots**: 2 (`CityOWNeelysBarMessage`), 3 (`PlaythroughStompedDeadEnemies`), 4 (`AngelasKnifeInvestigation`), 8 (`HotelFWListenedSickbedConversation`), 9 (`WestCityFWInteractedAllAtHeavensNight`), 10 (`WestCityFWMariaRedirectionsComments`), 11 (`WestCityFWMariaInteractions`), 12 (`HospitalFWLyingMariaInteractions`), 13 (`LabyrinthMariaRooms`), 15 (`HotelFWKilledAllDefenselessEnemies`), 16 (`PlaythroughKilledEnemies`), 17 (`MaryItemsInvestigation`), 18 (`PlaythroughMariaReceivedDamage`), 19 (`PlaythroughHealingExcess`), 20 (`PlaythroughBadHealth`).
- Seen endings come from `UcaSave.sav` and/or `PersistentData.sav` in the same folder (read-only).

## Build the exe
`build_exe.bat` -> `dist\SH2EndingTracker.exe` (PyInstaller --onefile --windowed).
