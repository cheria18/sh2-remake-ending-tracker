import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

import parser as gvas
import scoring


def fs(s):
    b = s.encode() + b"\x00"
    return struct.pack("<i", len(b)) + b


def prop(name, ptype, payload, header=b""):
    return fs(name) + fs(ptype) + struct.pack("<q", len(payload)) + header + b"\x00" + payload


def build():
    d = b"GVAS" + struct.pack("<iii", 3, 522, 1008) + struct.pack("<HHHI", 5, 3, 2, 1) + fs("++UE5+Release")
    d += struct.pack("<ii", 3, 0) + fs("/Script/SH2.SaveGame")
    d += prop("PlaythroughKilledEnemies_3_" + "A" * 32, "IntProperty", struct.pack("<i", 120))
    d += prop("PlaythroughBadHealth", "FloatProperty", struct.pack("<f", 150.5))
    d += fs("WestCityFWMariaInteractions") + fs("BoolProperty") + struct.pack("<q", 0) + b"\x01\x00"
    d += prop("WoodsideCoinPuzzle", "EnumProperty", fs("EWoodside::Snake"), fs("EWoodside"))
    arr = struct.pack("<i", 1) + fs("EEnding::Leave")
    d += prop("AlreadySeenEndings", "ArrayProperty", arr, fs("EnumProperty"))
    d += fs("None")
    return d


def test_parse_typed_values(tmp_path):
    p = tmp_path / "a.sav"; p.write_bytes(build())
    ps = gvas.load_save(str(p), scoring.ENDING_KEYS)
    v = ps.values(scoring.ENDING_KEYS)
    assert v["PlaythroughKilledEnemies"] == 120
    assert abs(v["PlaythroughBadHealth"] - 150.5) < 1e-6
    assert v["WestCityFWMariaInteractions"] is True
    assert v["WoodsideCoinPuzzle"] == "EWoodside::Snake"
    assert v["AlreadySeenEndings"] == ["EEnding::Leave"]
    assert ps.header["EngineVersion"] == "5.3.2"
    assert not ps.parse_errors and ps.hits
    r = scoring.calculate(v, v["AlreadySeenEndings"])
    assert r.totals[scoring.LEAVE] == 7 and r.totals[scoring.MARIA] == 4


def test_zlib_container(tmp_path):
    p = tmp_path / "z.sav"; p.write_bytes(zlib.compress(build()))
    ps = gvas.load_save(str(p), scoring.ENDING_KEYS)
    assert "zlib" in ps.container and ps.values(["PlaythroughKilledEnemies"])["PlaythroughKilledEnemies"] == 120


def test_truncated_falls_back(tmp_path):
    p = tmp_path / "t.sav"; p.write_bytes(build()[:-120])
    ps = gvas.load_save(str(p), scoring.ENDING_KEYS)  # must not raise
    assert ps.lookup("PlaythroughKilledEnemies") is not None


def test_errors(tmp_path):
    import pytest
    with pytest.raises(gvas.SaveError):
        gvas.load_save(str(tmp_path / "missing.sav"), [])
    (tmp_path / "e.sav").write_bytes(b"")
    with pytest.raises(gvas.SaveError):
        gvas.load_save(str(tmp_path / "e.sav"), [])
    (tmp_path / "g.sav").write_bytes(os.urandom(500))
    with pytest.raises(gvas.SaveError):
        gvas.load_save(str(tmp_path / "g.sav"), scoring.ENDING_KEYS)


REAL = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "testsaves")


def _real(name):
    import pytest
    path = os.path.join(REAL, name)
    if not os.path.isfile(path):
        pytest.skip(f"{name} not available")
    return gvas.load_save(path, scoring.ENDING_KEYS).values(scoring.ENDING_KEYS)


def test_all_confirmed_slot_mappings():
    expected = {
        2: ("CityOWNeelysBarMessage", "confirmed"),
        3: ("PlaythroughStompedDeadEnemies", "confirmed"),
        4: ("AngelasKnifeInvestigation", "confirmed"),
        8: ("HotelFWListenedSickbedConversation", "confirmed"),
        9: ("WestCityFWInteractedAllAtHeavensNight", "confirmed"),
        10: ("WestCityFWMariaRedirectionsComments", "confirmed"),
        11: ("WestCityFWMariaInteractions", "confirmed"),
        12: ("HospitalFWLyingMariaInteractions", "confirmed"),
        13: ("LabyrinthMariaRooms", "confirmed"),
        15: ("HotelFWKilledAllDefenselessEnemies", "confirmed"),
        16: ("PlaythroughKilledEnemies", "confirmed"),
        17: ("MaryItemsInvestigation", "confirmed"),
        18: ("PlaythroughMariaReceivedDamage", "confirmed"),
        19: ("PlaythroughHealingExcess", "confirmed"),
        20: ("PlaythroughBadHealth", "confirmed"),
    }
    assert gvas.SLOT_MAP == expected


def test_icon_multi_resolution():
    from main import resource_path
    ico = resource_path("icon.ico")
    assert os.path.isfile(ico)
    raw = open(ico, "rb").read()
    rsv, typ, cnt = struct.unpack_from("<HHH", raw, 0)
    assert (rsv, typ) == (0, 1)
    sizes = sorted((raw[6 + 16 * i] or 256, raw[6 + 16 * i + 1] or 256) for i in range(cnt))
    assert sizes == [(16, 16), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)]


def test_ui_loads_real_or_synthetic_save(tmp_path, monkeypatch):
    monkeypatch.setenv("QT_QPA_PLATFORM", "offscreen")
    from PyQt6.QtWidgets import QApplication
    import ui
    app = QApplication.instance() or QApplication([])
    win = ui.MainWindow()
    assert not win.windowIcon().isNull()
    target = os.path.join(REAL, "SaveGameData_0.sav")
    if os.path.isfile(target):
        win.load(target)
        assert win.path_lbl.text() == "SaveGameData_0.sav"
        assert win.path_lbl.toolTip() == target
        assert win.ending_lbl.text() == "In Water Ending"
        assert win.cards["Leave"].score.text() == "11"
        assert win.cards["Maria"].score.text() == "3"
        assert win.cards["In Water"].score.text() == "13"
    else:
        p = tmp_path / "a.sav"
        p.write_bytes(build())
        win.load(str(p))
        assert win.path_lbl.text() == "a.sav"
        assert win.path_lbl.toolTip() == str(p)
        assert win.ending_lbl.text() == "Leave Ending"
    win.close()


def test_real_heal_saves():
    before, after = _real("before_heal.sav"), _real("after_heal.sav")
    assert before["PlaythroughHealingExcess"] == 86
    assert after["PlaythroughHealingExcess"] == 164   # +78: healed at 78/100 HP
    assert "PlaythroughMariaReceivedDamage" not in after
