import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from scoring import calculate, LEAVE, MARIA, WATER


def t(values, seen=None):
    return calculate(values, seen).totals


def test_base_points_empty_save():
    r = calculate({})
    assert r.totals == {LEAVE: 5, MARIA: 3, WATER: 2}
    assert r.winner == LEAVE and not r.tie_break and r.gap == 2


def test_missing_fields_are_not_triggered():
    r = calculate({})
    assert all(not x.present and x.display_value == "Not Triggered / Default" for x in r.results)


def test_kills_low_gives_leave():
    assert t({"PlaythroughKilledEnemies": 150})[LEAVE] == 6
    assert t({"PlaythroughKilledEnemies": 151})[LEAVE] == 5


def test_kills_high_gives_water():
    assert t({"PlaythroughKilledEnemies": 350})[WATER] == 2
    assert t({"PlaythroughKilledEnemies": 351})[WATER] == 3
    assert t({"PlaythroughKilledEnemies": 351})[LEAVE] == 5


def test_thresholds_inclusive_exclusive():
    assert t({"PlaythroughHealingExcess": 600})[LEAVE] == 6
    assert t({"PlaythroughHealingExcess": 599.9})[LEAVE] == 5
    assert t({"PlaythroughBadHealth": 100.0})[WATER] == 2
    assert t({"PlaythroughBadHealth": 100.01})[WATER] == 3
    assert t({"PlaythroughStompedDeadEnemies": 30})[WATER] == 2
    assert t({"PlaythroughStompedDeadEnemies": 31})[WATER] == 3
    assert t({"AngelasKnifeInvestigation": 2})[WATER] == 2
    assert t({"AngelasKnifeInvestigation": 3})[WATER] == 3
    r_knife = [x for x in calculate({"AngelasKnifeInvestigation": 2}).results
               if x.factor.prop == "AngelasKnifeInvestigation"][0]
    assert r_knife.display_value == "2 / 3"
    assert r_knife.factor.threshold_text == ">= 3 -> In Water +1"


def test_mary_items_awards_two():
    r = t({"MaryItemsInvestigation": 3})
    assert r[LEAVE] == 6 and r[WATER] == 3
    assert t({"MaryItemsInvestigation": 2}) == {LEAVE: 5, MARIA: 3, WATER: 2}


def test_negative_penalties():
    assert t({"PlaythroughMariaReceivedDamage": 51})[MARIA] == 2
    assert t({"PlaythroughMariaReceivedDamage": 50})[MARIA] == 3
    r = t({"WestCityFWMariaRedirectionsComments": 7})
    assert r[WATER] == 1 and r[LEAVE] == 4
    assert t({"WestCityFWMariaRedirectionsComments": 6})[WATER] == 2


def test_enum_rules_with_wrappers():
    assert t({"WoodsideCoinPuzzle": "EWoodsideCoin::Man"})[WATER] == 3
    assert t({"WoodsideCoinPuzzle": "NewEnumerator_Woman"})[MARIA] == 4
    assert t({"WoodsideCoinPuzzle": "Snake"})[LEAVE] == 6
    assert t({"PyramidHeadBossFightOutcome": "Denied"})[LEAVE] == 6
    assert t({"PyramidHeadBossFightOutcome": "Forced"})[WATER] == 3
    assert t({"PyramidHeadBossFightOutcome": "Default"}) == {LEAVE: 5, MARIA: 3, WATER: 2}


def test_prison_mirror_hotel_enums():
    assert t({"PrisonGallowPuzzle": "Eddie"}) == {LEAVE: 6, MARIA: 3, WATER: 3}
    assert t({"PrisonGallowPuzzle": "Angela"}) == {LEAVE: 6, MARIA: 3, WATER: 3}
    assert t({"PrisonGallowPuzzle": "James"})[MARIA] == 4
    assert t({"HotelOWMirrorPuzzle": "Ripe"})[MARIA] == 4
    assert t({"HotelOWMirrorPuzzle": "Fresh"})[MARIA] == 4
    assert t({"HotelOWMirrorPuzzle": "Rotten"}) == {LEAVE: 6, MARIA: 3, WATER: 3}
    assert t({"HotelFWPyramidHeadBossAftermath": "RustEgg"}) == {LEAVE: 6, MARIA: 3, WATER: 3}
    assert t({"HotelFWPyramidHeadBossAftermath": "ScarletEgg"})[MARIA] == 4


def test_bool_flags():
    for k in ("WestCityFWMariaInteractions", "WestCityFWInteractedAllAtHeavensNight",
              "HospitalFWLyingMariaInteractions", "LabyrinthMariaRooms"):
        assert t({k: True})[MARIA] == 4
        assert t({k: False})[MARIA] == 3
    assert t({"CityOWNeelysBarMessage": True})[WATER] == 3
    assert t({"HotelFWKilledAllDefenselessEnemies": True})[WATER] == 3
    assert t({"HotelFWListenedSickbedConversation": True}) == {LEAVE: 6, MARIA: 3, WATER: 3}


def test_clear_winner_maria():
    v = {"WestCityFWMariaInteractions": True, "WestCityFWInteractedAllAtHeavensNight": True,
         "HospitalFWLyingMariaInteractions": True, "LabyrinthMariaRooms": True,
         "PlaythroughKilledEnemies": 200}
    r = calculate(v)
    assert r.totals[MARIA] == 7 and r.winner == MARIA and not r.tie_break and r.gap == 2


def test_tie_default_priority_leave_over_maria():
    v = {"WestCityFWMariaInteractions": True, "HospitalFWLyingMariaInteractions": True,
         "PlaythroughKilledEnemies": 200}  # Leave 5, Maria 5
    r = calculate(v)
    assert r.totals[LEAVE] == r.totals[MARIA] == 5
    assert r.winner == LEAVE and r.tie_break


def test_tie_prefers_unseen_ending():
    v = {"WestCityFWMariaInteractions": True, "HospitalFWLyingMariaInteractions": True,
         "PlaythroughKilledEnemies": 200}
    r = calculate(v, seen=["Leave"])
    assert r.winner == MARIA and r.tie_break
    r = calculate(v, seen=["EEnding::Leave", "Maria"])  # none unseen among tied -> default
    assert r.winner == LEAVE


def test_tie_seen_unavailable_uses_default_and_water_last():
    v = {"MaryItemsInvestigation": 3, "PlaythroughMariaReceivedDamage": 99,
         "PlaythroughKilledEnemies": 200}
    # Leave 6, Maria 2, Water 3 -> no tie
    assert calculate(v).winner == LEAVE
    v2 = {"PlaythroughKilledEnemies": 400, "WestCityFWMariaRedirectionsComments": 9}
    # Leave 4, Maria 3, Water 2 +1 -1 = 2 -> Leave
    assert calculate(v2).winner == LEAVE


def test_three_way_tie_unseen_order():
    from scoring import resolve_winner
    totals = {LEAVE: 5, MARIA: 5, WATER: 5}
    assert resolve_winner(totals, None)[0] == LEAVE
    assert resolve_winner(totals, ["Leave"])[0] == MARIA
    assert resolve_winner(totals, ["Leave", "Maria"])[0] == WATER
    assert resolve_winner(totals, [])[0] == LEAVE


def test_gap_with_tiebreak_is_zero():
    v = {"WestCityFWMariaInteractions": True, "HospitalFWLyingMariaInteractions": True,
         "PlaythroughKilledEnemies": 200}
    assert calculate(v).gap == 0
