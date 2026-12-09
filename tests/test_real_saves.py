import os
import struct
import sys
import zlib

import pytest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

import parser as gvas
import scoring
from test_parser import fs, prop, build

TESTSAVES = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "testsaves")


def slot(kind=None, val=None, enum_type=None):
    if kind is None:
        return fs("None") + b"\x00" * 4
    if kind == "int":
        body = fs("Value") + fs("IntProperty") + struct.pack("<q", 4) + b"\x00" + struct.pack("<i", val)
    elif kind == "float":
        body = fs("Value") + fs("FloatProperty") + struct.pack("<q", 4) + b"\x00" + struct.pack("<f", val)
    elif kind == "bool":
        body = fs("Value") + fs("BoolProperty") + struct.pack("<q", 0) + bytes([1 if val else 0, 0])
    else:
        v = fs(val)
        body = fs("Value") + fs("EnumProperty") + struct.pack("<q", len(v)) + fs(enum_type) + b"\x00" + v
    return body + fs("None") + b"\x00" * 4


def make_container(slots, savepoint="PrisonYard"):
    comp = fs("EndingsComponent") + struct.pack("<I", 999) + b"\x00" * 40 + fs("None") + b"\x00" * 8
    comp += b"".join(slots) + fs("None") + b"\x00" * 4
    b = build()
    gv = b[:b.find(b"PlaythroughKilledEnemies") - 4] + comp + fs("FXComponent")
    z = zlib.compress(gv)
    head = struct.pack("<ii", 0x62, 1) + fs("/Script/SHProto.SHSaveGame") + fs("SavePoint") + fs(savepoint) + b"\x01\x01"
    return head + b"YDBx" + struct.pack("<II", len(z), len(gv)) + z


def layout():
    s = [slot() for _ in range(20)]
    s[0] = slot("enum", "ESHWoodsideCoinPuzzleEndingFactorValue::SnakeCoin", "ESHWoodsideCoinPuzzleEndingFactorValue")
    s[2] = slot("int", 31)
    s[15] = slot("int", 120)
    s[7] = slot("enum", "ESHHotelOWMirrorPuzzleEndingFactorValue::Rotten", "ESHHotelOWMirrorPuzzleEndingFactorValue")
    return s


def test_synthetic_sh2_container(tmp_path):
    p = tmp_path / "SaveGameData_1.sav"
    p.write_bytes(make_container(layout()))
    ps = gvas.load_save(str(p), scoring.ENDING_KEYS)
    assert ps.meta["SavePoint"] == "PrisonYard" and "YDBx" in ps.container
    v = ps.values(scoring.ENDING_KEYS)
    assert v["PlaythroughStompedDeadEnemies"] == 31
    assert v["PlaythroughKilledEnemies"] == 120
    assert v["WoodsideCoinPuzzle"].endswith("SnakeCoin")
    assert v["HotelOWMirrorPuzzle"].endswith("Rotten")      # identified by enum type, not slot
    r = scoring.calculate(v, v.get("AlreadySeenEndings"))
    # Leave 5 +kills<=150 +snake +rotten ; Water 2 +stomp>30 +rotten
    assert r.totals == {"Leave": 8, "Maria": 3, "In Water": 4}


def test_confirmed_hotel_and_counter_slots(tmp_path):
    s = [slot() for _ in range(21)]
    s[0] = slot("enum", "ESHWoodsideCoinPuzzleEndingFactorValue::ManCoin", "ESHWoodsideCoinPuzzleEndingFactorValue")
    s[1] = slot("bool", True)    # slot 2: CityOWNeelysBarMessage (Water+1)
    s[2] = slot("int", 50)       # slot 3: PlaythroughStompedDeadEnemies (Water+1)
    s[3] = slot("int", 3)        # slot 4: AngelasKnifeInvestigation (Water+1)
    s[4] = slot("enum", "ESHPrisonGallowPuzzleEndingFactorValue::EddieOrAngelaRepresentation", "ESHPrisonGallowPuzzleEndingFactorValue")
    s[5] = slot("enum", "ESHHotelOWMirrorPuzzleEndingFactorValue::RottenApple", "ESHHotelOWMirrorPuzzleEndingFactorValue")
    s[6] = slot("enum", "ESHHotelFWPyramidHeadBossAftermathEndingFactorValue::RustEgg", "ESHHotelFWPyramidHeadBossAftermathEndingFactorValue")
    s[7] = slot("bool", True)    # slot 8: HotelFWListenedSickbedConversation (Leave+1, Water+1)
    s[8] = slot("bool", True)    # slot 9: WestCityFWInteractedAllAtHeavensNight (Maria+1)
    s[9] = slot("int", 3)        # slot 10: WestCityFWMariaRedirectionsComments (<7 -> neutral)
    s[10] = slot("bool", True)   # slot 11: WestCityFWMariaInteractions (Maria+1)
    s[11] = slot("bool", True)   # slot 12: HospitalFWLyingMariaInteractions (Maria+1)
    s[12] = slot("bool", True)   # slot 13: LabyrinthMariaRooms (Maria+1)
    s[13] = slot("enum", "ESHPyramidHeadBossFightOutcomeEndingFactorValue::Default", "ESHPyramidHeadBossFightOutcomeEndingFactorValue")
    s[14] = slot("bool", True)   # slot 15: HotelFWKilledAllDefenselessEnemies (Water+1)
    s[15] = slot("int", 367)     # slot 16: PlaythroughKilledEnemies (>350 -> Water+1)
    s[16] = slot("int", 32)      # slot 17: MaryItemsInvestigation (>=3 -> Leave+1, Water+1)
    s[17] = slot("int", 60)      # slot 18: PlaythroughMariaReceivedDamage (>50 -> Maria-1)
    s[18] = slot("int", 820)     # slot 19: PlaythroughHealingExcess (>=600 -> Leave+1)
    s[19] = slot("float", 125.5) # slot 20: PlaythroughBadHealth (>100 -> Water+1)
    p = tmp_path / "SaveGameData_1.sav"
    p.write_bytes(make_container(s, savepoint="A_HotelFW_FinalBossFightStart"))
    ps = gvas.load_save(str(p), scoring.ENDING_KEYS)
    assert ps.slot_notes == []
    v = ps.values(scoring.ENDING_KEYS)
    assert v["CityOWNeelysBarMessage"] is True
    assert v["AngelasKnifeInvestigation"] == 3
    assert v["HotelFWListenedSickbedConversation"] is True
    assert v["WestCityFWInteractedAllAtHeavensNight"] is True
    assert v["WestCityFWMariaRedirectionsComments"] == 3
    assert v["WestCityFWMariaInteractions"] is True
    assert v["HospitalFWLyingMariaInteractions"] is True
    assert v["LabyrinthMariaRooms"] is True
    assert v["HotelFWKilledAllDefenselessEnemies"] is True
    assert v["MaryItemsInvestigation"] == 32
    assert v["PlaythroughMariaReceivedDamage"] == 60
    assert v["PlaythroughHealingExcess"] == 820
    assert v["PlaythroughBadHealth"] == pytest.approx(125.5, abs=1e-4)
    r = scoring.calculate(v)
    # Leave: 5 +1(Prison) +1(Mirror) +1(Egg) +1(Sickbed) +1(Mary) +1(Heal) = 11
    # Maria: 3 +4(all 4 Maria bools) -1(MariaDamage=60>50) = 6
    # Water: 2 +1(Coin) +1(Neelys) +1(Stomps) +1(Knife) +1(Prison) +1(Mirror) +1(Egg) +1(Sickbed) +1(Defenseless) +1(Kills) +1(Mary) +1(BadHealth) = 14
    assert r.totals == {"Leave": 11, "Maria": 6, "In Water": 14}
    assert r.winner == "In Water"


def test_uca_and_persistent_sibling_seen_endings(tmp_path):
    (tmp_path / "SaveGameData_1.sav").write_bytes(make_container(layout()))
    uca = (fs("EndingLeave") + fs("EndingLeave") + struct.pack("<I", 1)
           + fs("EndingMaria") + fs("EndingMaria") + struct.pack("<I", 0)
           + fs("EndingInWater") + fs("EndingInWater") + struct.pack("<I", 1))
    (tmp_path / "UcaSave.sav").write_bytes(b"GVAS" + b"\x00" * 60 + uca)
    ps = gvas.load_save(str(tmp_path / "SaveGameData_1.sav"), scoring.ENDING_KEYS)
    seen = ps.values(scoring.ENDING_KEYS)["AlreadySeenEndings"]
    assert seen == ["Leave", "In Water"]
    # Tie-breaker with Leave & In Water already seen prefers unseen Maria when Maria is tied
    assert scoring.resolve_winner({"Leave": 8, "Maria": 8, "In Water": 8}, seen)[0] == "Maria"
    # When only Leave & In Water are tied (both seen), falls back to default priority (Leave)
    assert scoring.resolve_winner({"Leave": 10, "Maria": 4, "In Water": 10}, seen)[0] == "Leave"

    # Also test PersistentData.sav alone (without UcaSave.sav)
    (tmp_path / "UcaSave.sav").unlink()
    pers = (b"GVAS" + struct.pack("<iii", 3, 522, 1008) + struct.pack("<HHHI", 5, 1, 1, 1)
            + fs("++UE5+Release-5.1") + struct.pack("<ii", 3, 0)
            + fs("/Script/SHProto.SHPersistentSaveData")
            + fs("bHasSeenLeaveEnding") + fs("BoolProperty") + struct.pack("<q", 0) + b"\x01\x00"
            + fs("bHasSeenInWaterEnding") + fs("BoolProperty") + struct.pack("<q", 0) + b"\x01\x00"
            + fs("None"))
    (tmp_path / "PersistentData.sav").write_bytes(pers)
    ps2 = gvas.load_save(str(tmp_path / "SaveGameData_1.sav"), scoring.ENDING_KEYS)
    assert ps2.values(scoring.ENDING_KEYS)["AlreadySeenEndings"] == ["Leave", "In Water"]


@pytest.mark.skipif(not os.path.isdir(TESTSAVES), reason="real saves not present")
def test_real_saves_expected_scores():
    exp = {
        # file -> (SavePoint, (Leave, Maria, In Water), expected_winner)
        "SaveGameData_9.sav": ("M_HotelOW_2F_ReadingRoom", (8, 3, 7), "Leave"),
        "SaveGameData_10.sav": ("M_HotelOW_2F_ReadingRoom", (9, 3, 8), "Leave"),
        "SaveGameData_11.sav": ("M_HotelOW_2F_ReadingRoom", (9, 3, 9), "Leave"),
        "SaveGameData_12.sav": ("M_HotelOW_ElevatorRoom", (9, 3, 9), "Leave"),
        "SaveGameData_3.sav": ("M_HotelOW_VenusBar", (9, 3, 9), "Leave"),
        "SaveGameData_4.sav": ("M_HotelOW_ElevatorRoom", (9, 3, 9), "Leave"),
        "SaveGameData_5.sav": ("HotelFW_ReadingRoom", (9, 3, 9), "Leave"),
        "SaveGameData_6.sav": ("HotelFW_VenusTearsBar", (9, 3, 9), "Leave"),
        "SaveGameData_7.sav": ("HotelFW_HotelEntrance", (9, 3, 9), "Leave"),
        "SaveGameData_8.sav": ("HotelFW_HotelEntrance", (9, 3, 11), "In Water"),
        "SaveGameData_1.sav": ("A_HotelFW_FinalBossFightStart", (11, 3, 13), "In Water"),
        "SaveGameData_2.sav": ("A_HotelFW_FinalBossFightPhase2", (11, 3, 13), "In Water"),
        "SaveGameData_0.sav": ("A_HotelFW_FinalBossFightPhase3", (11, 3, 13), "In Water"),
    }
    checked = 0
    for name, (sp, tot, win) in exp.items():
        fp = os.path.join(TESTSAVES, name)
        if not os.path.isfile(fp):
            continue
        ps = gvas.load_save(fp, scoring.ENDING_KEYS)
        if ps.meta.get("SavePoint") != sp:
            continue
        checked += 1
        assert ps.slot_notes == [], f"unexpected unmapped slots in {name}: {ps.slot_notes}"
        assert ps.meta.get("SaveType") in ("SavePoint", "Autosave"), name
        v = ps.values(scoring.ENDING_KEYS)
        assert v["CityOWNeelysBarMessage"] is True
        assert "WestCityFWMariaInteractions" not in v
        r = scoring.calculate(v, v.get("AlreadySeenEndings"))
        assert (r.totals["Leave"], r.totals["Maria"], r.totals["In Water"]) == tot, name
        assert r.winner == win, name

    if os.path.isfile(os.path.join(TESTSAVES, "SaveGameData_8.sav")) and checked:
        v8 = gvas.load_save(os.path.join(TESTSAVES, "SaveGameData_8.sav"), scoring.ENDING_KEYS).values(scoring.ENDING_KEYS)
        assert v8["HotelFWKilledAllDefenselessEnemies"] is True
        assert v8["AngelasKnifeInvestigation"] == 3
        assert v8["MaryItemsInvestigation"] == 32
        assert v8["HotelOWMirrorPuzzle"].endswith("RottenApple")

    if os.path.isfile(os.path.join(TESTSAVES, "SaveGameData_0.sav")) and checked:
        v0 = gvas.load_save(os.path.join(TESTSAVES, "SaveGameData_0.sav"), scoring.ENDING_KEYS).values(scoring.ENDING_KEYS)
        assert v0["HotelFWPyramidHeadBossAftermath"].endswith("RustEgg")
        assert v0["HotelFWListenedSickbedConversation"] is True
        assert v0["PlaythroughBadHealth"] == pytest.approx(11.2273, abs=1e-3)
        if os.path.isfile(os.path.join(TESTSAVES, "UcaSave.sav")):
            assert v0["AlreadySeenEndings"] == ["Leave", "In Water"]
