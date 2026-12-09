"""Ending scoring engine for SH2 Remake. Pure Python, no Qt dependency."""
from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any, Callable, Optional

LEAVE, MARIA, WATER = "Leave", "Maria", "In Water"
ENDINGS = (LEAVE, MARIA, WATER)
BASE_POINTS = {LEAVE: 5, MARIA: 3, WATER: 2}
DEFAULT_PRIORITY = (LEAVE, MARIA, WATER)
NOT_TRIGGERED = "Not Triggered / Default"


@dataclass
class Factor:
    prop: str              # exact internal property name
    name: str              # human readable
    group: str             # "counter" | "story"
    description: str
    threshold_text: str    # e.g. ">= 600 -> Leave +1"
    evaluator: Callable[[Any], dict]
    target: Optional[float] = None   # for "x / target" display
    kind: str = "number"   # number | bool | enum


@dataclass
class FactorResult:
    factor: Factor
    raw: Any                # None when missing
    display_value: str
    deltas: dict = field(default_factory=dict)  # ending -> int
    present: bool = True


@dataclass
class ScoreResult:
    totals: dict
    results: list
    winner: str
    tie_break: bool
    tied: list
    gap: int
    ranking: list


# ---------- value helpers ----------
def _num(v):
    if v is None or isinstance(v, bool):
        return float(v) if isinstance(v, bool) else None
    try:
        return float(v)
    except (TypeError, ValueError):
        return None


def to_bool(v) -> bool:
    if isinstance(v, str):
        return v.strip().lower() in ("true", "1", "yes")
    return bool(v)


def enum_tail(v) -> str:
    """'EFoo::Bar' -> 'bar' (lowercase)."""
    if v is None:
        return ""
    s = str(v)
    for sep in ("::", "."):
        if sep in s:
            s = s.rsplit(sep, 1)[1]
    return s.strip().lower()


# ---------- evaluators ----------
def _num_rule(rules):
    """rules: list of (predicate, {ending: delta})"""
    def ev(v):
        n = _num(v)
        out: dict = {}
        if n is None:
            return out
        for pred, d in rules:
            if pred(n):
                for k, x in d.items():
                    out[k] = out.get(k, 0) + x
        return out
    return ev


def _bool_rule(d):
    return lambda v: dict(d) if (v is not None and to_bool(v)) else {}


def _enum_rule(mapping):
    """mapping: list of (substring tokens tuple, deltas). Matches on enum tail,
    tolerant of wrappers/prefixes (e.g. 'EWoodsideCoin::Snake', 'NewEnumerator1')."""
    def ev(v):
        t = enum_tail(v)
        if not t:
            return {}
        for tokens, d in mapping:
            if any(tok in t for tok in tokens):
                return dict(d)
        return {}
    return ev


FACTORS: list = [
    Factor("PlaythroughHealingExcess", "Healing Excess", "counter",
           "Total health restored beyond max HP. Over-heal with items (e.g. use drinks/syringes at near-full health) to reach 600.",
           ">= 600 -> Leave +1", _num_rule([(lambda n: n >= 600, {LEAVE: 1})]), 600),
    Factor("PlaythroughBadHealth", "Time at Bad Health", "counter",
           "Weighted low-health score. Accumulates rapidly only at critical near-death HP (<20 HP, pulsing cross); red vignette at ~20+ HP barely adds to it.",
           "> 100.00 -> In Water +1", _num_rule([(lambda n: n > 100.0, {WATER: 1})]), 100),
    Factor("PlaythroughKilledEnemies", "Enemies Killed", "counter",
           "Total enemies killed. Few kills (<=150) favor Leave; many (>350) favor In Water.",
           "<= 150 -> Leave +1; > 350 -> In Water +1",
           _num_rule([(lambda n: n <= 150, {LEAVE: 1}), (lambda n: n > 350, {WATER: 1})]), 350),
    Factor("PlaythroughStompedDeadEnemies", "Stomped Dead Enemies", "counter",
           "Stomping downed enemies. More than 30 stomps favors In Water; avoid stomping.",
           "> 30 -> In Water +1", _num_rule([(lambda n: n > 30, {WATER: 1})]), 30),
    Factor("MaryItemsInvestigation", "Mary Items Investigated", "counter",
           "Examine Mary-related items (letters, photos, etc.). 3 or more gives Leave and In Water +1.",
           ">= 3 -> Leave +1, In Water +1",
           _num_rule([(lambda n: n >= 3, {LEAVE: 1, WATER: 1})]), 3),
    Factor("AngelasKnifeInvestigation", "Angela's Knife Inspections", "counter",
           "Number of times Angela's knife was inspected. 3 or more inspections favors In Water.",
           ">= 3 -> In Water +1", _num_rule([(lambda n: n >= 3, {WATER: 1})]), 3),
    Factor("PlaythroughMariaReceivedDamage", "Damage Maria Received", "counter",
           "Damage taken by Maria. Protect her; over 50 is a Maria penalty.",
           "> 50 -> Maria -1", _num_rule([(lambda n: n > 50, {MARIA: -1})]), 50),
    Factor("WestCityFWMariaRedirectionsComments", "Maria Redirection Comments (West City)", "counter",
           "Maria's comments when you wander off the path in West Town. 7+ is a penalty to In Water and Leave.",
           ">= 7 -> In Water -1, Leave -1",
           _num_rule([(lambda n: n >= 7, {WATER: -1, LEAVE: -1})]), 7),

    Factor("WoodsideCoinPuzzle", "Woodside Apartments Coin Puzzle", "story",
           "Coin chosen in the Woodside puzzle. Man -> In Water; Woman -> Maria; Snake -> Leave.",
           "Man: Water+1 / Woman: Maria+1 / Snake: Leave+1",
           _enum_rule([(("woman",), {MARIA: 1}), (("man",), {WATER: 1}), (("snake",), {LEAVE: 1})]), kind="enum"),
    Factor("PyramidHeadBossFightOutcome", "Pyramid Head Boss Fight Outcome", "story",
           "Denied -> Leave +1; Forced -> In Water +1; Default -> no change.",
           "Denied: Leave+1 / Forced: Water+1",
           _enum_rule([(("denied",), {LEAVE: 1}), (("forced",), {WATER: 1})]), kind="enum"),
    Factor("WestCityFWMariaInteractions", "Maria Interactions (West City)", "story",
           "Interact with Maria's optional dialogue in West Town.", "True -> Maria +1",
           _bool_rule({MARIA: 1}), kind="bool"),
    Factor("WestCityFWInteractedAllAtHeavensNight", "All Interactions at Heaven's Night", "story",
           "Interact with everything available at Heaven's Night.", "True -> Maria +1",
           _bool_rule({MARIA: 1}), kind="bool"),
    Factor("HospitalFWLyingMariaInteractions", "Lying Maria Interactions (Hospital)", "story",
           "Interact with Maria while she lies in the hospital.", "True -> Maria +1",
           _bool_rule({MARIA: 1}), kind="bool"),
    Factor("CityOWNeelysBarMessage", "Neely's Bar Message", "story",
           "Read the message at Neely's Bar.", "True -> In Water +1",
           _bool_rule({WATER: 1}), kind="bool"),
    Factor("PrisonGallowPuzzle", "Prison Gallows Puzzle", "story",
           "Eddie or Angela representation -> Leave +1 and In Water +1; James -> Maria +1.",
           "Eddie/Angela: Leave+1, Water+1 / James: Maria+1",
           _enum_rule([(("eddie", "angela"), {LEAVE: 1, WATER: 1}), (("james",), {MARIA: 1})]), kind="enum"),
    Factor("LabyrinthMariaRooms", "Labyrinth Maria Rooms", "story",
           "Visit the Maria-related rooms in the Labyrinth.", "True -> Maria +1",
           _bool_rule({MARIA: 1}), kind="bool"),
    Factor("HotelOWMirrorPuzzle", "Hotel Mirror Puzzle", "story",
           "Fresh/Ripe -> Maria +1; Rotten -> In Water +1 and Leave +1.",
           "Fresh/Ripe: Maria+1 / Rotten: Water+1, Leave+1",
           _enum_rule([(("fresh", "ripe"), {MARIA: 1}), (("rotten",), {WATER: 1, LEAVE: 1})]), kind="enum"),
    Factor("HotelFWKilledAllDefenselessEnemies", "Killed All Defenseless Enemies (Hotel)", "story",
           "Kill every defenseless enemy in the Hotel.", "True -> In Water +1",
           _bool_rule({WATER: 1}), kind="bool"),
    Factor("HotelFWPyramidHeadBossAftermath", "Hotel Pyramid Head Aftermath", "story",
           "RustEgg -> In Water +1 and Leave +1; ScarletEgg -> Maria +1.",
           "RustEgg: Water+1, Leave+1 / ScarletEgg: Maria+1",
           _enum_rule([(("rust",), {WATER: 1, LEAVE: 1}), (("scarlet",), {MARIA: 1})]), kind="enum"),
    Factor("HotelFWListenedSickbedConversation", "Listened to Sickbed Conversation", "story",
           "Listen to the sickbed conversation in the Hotel.", "True -> In Water +1, Leave +1",
           _bool_rule({WATER: 1, LEAVE: 1}), kind="bool"),
]

INFO_PROPS = ["AlreadySeenEndings", "UFOEnding", "BlissEnding"]
ENDING_KEYS = [f.prop for f in FACTORS] + INFO_PROPS


def format_value(f: Factor, raw) -> str:
    if raw is None:
        return NOT_TRIGGERED
    if f.kind == "number":
        n = _num(raw)
        if n is None:
            return str(raw)
        s = f"{n:.2f}" if f.prop == "PlaythroughBadHealth" else (str(int(n)) if n == int(n) else f"{n:.2f}")
        if f.target is not None:
            t = f"{f.target:.2f}" if f.prop == "PlaythroughBadHealth" else str(int(f.target))
            return f"{s} / {t}"
        return s
    if f.kind == "bool":
        return "True" if to_bool(raw) else "False"
    return str(raw).split("::")[-1]


def seen_endings_set(seen) -> Optional[set]:
    """Normalize AlreadySeenEndings (list/str/None) into a set of ending names
    among Leave/Maria/In Water; None if data unavailable."""
    if seen is None:
        return None
    out = set()
    for it in _flatten(seen):
        s = str(it).lower().replace(" ", "").replace("_", "")
        if "leave" in s:
            out.add(LEAVE)
        if "maria" in s:
            out.add(MARIA)
        if "water" in s:
            out.add(WATER)
    return out


def resolve_winner(totals: dict, seen=None):
    """Returns (winner, tie_break_used, tied_list)."""
    top = max(totals.values())
    tied = [e for e in DEFAULT_PRIORITY if totals[e] == top]
    if len(tied) == 1:
        return tied[0], False, tied
    seen_set = seen_endings_set(seen)
    pool = tied
    if seen_set is not None:
        unseen = [e for e in tied if e not in seen_set]
        if unseen:
            pool = unseen
    return pool[0], True, tied  # pool preserves default priority order


def calculate(values: dict, seen=None) -> ScoreResult:
    """values: {property_name: python value}. Missing keys -> default/no impact."""
    totals = dict(BASE_POINTS)
    results = []
    for f in FACTORS:
        raw = values.get(f.prop)
        deltas = f.evaluator(raw) if raw is not None else {}
        for k, d in deltas.items():
            totals[k] += d
        results.append(FactorResult(f, raw, format_value(f, raw), deltas, raw is not None))
    winner, tb, tied = resolve_winner(totals, seen)
    ranking = sorted(ENDINGS, key=lambda e: (-totals[e], DEFAULT_PRIORITY.index(e)))
    if winner != ranking[0]:
        ranking.remove(winner)
        ranking.insert(0, winner)
    gap = totals[ranking[0]] - totals[ranking[1]]
    return ScoreResult(totals, results, winner, tb, tied, gap, ranking)


def _flatten(v):
    if isinstance(v, (list, set)):
        for x in v:
            yield from _flatten(x)
    elif isinstance(v, tuple) and len(v) == 2:
        k, val = v  # map entry: key counts only if value truthy/unknown
        if isinstance(val, bool) and not val:
            return
        yield from _flatten(k)
    elif v is not None:
        yield v
