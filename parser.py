"""Modular read-only UE4/UE5 GVAS (.sav) parser with a fallback binary scanner."""
from __future__ import annotations

import re
import struct
import zlib
from dataclasses import dataclass, field
from typing import Any, Optional


class SaveError(Exception):
    """User-facing error while reading/parsing a save."""


@dataclass
class Prop:
    name: str
    type: str
    value: Any
    offset: int
    path: str = ""
    extra: str = ""   # enum type / struct type etc.


@dataclass
class ScanHit:
    key: str
    offset: int
    encoding: str
    hex_context: str
    ascii_context: str
    decoded: Optional[Prop] = None


@dataclass
class ParsedSave:
    path: str = ""
    size: int = 0
    container: str = "raw GVAS"
    header: dict = field(default_factory=dict)
    props: list = field(default_factory=list)       # flat list of Prop (recursive)
    parse_errors: list = field(default_factory=list)
    hits: list = field(default_factory=list)        # list[ScanHit]
    strings: list = field(default_factory=list)     # list[(offset, enc, text)]
    data_len: int = 0
    meta: dict = field(default_factory=dict)        # SH2 container header info
    slot_notes: list = field(default_factory=list)
    extras: dict = field(default_factory=dict)      # e.g. UcaSave ending flags

    def lookup(self, key: str) -> Optional[Prop]:
        for p in self.props:
            if name_matches(p.name, key):
                return p
        for h in self.hits:
            if h.key == key and h.decoded is not None:
                return h.decoded
        return None

    def values(self, keys) -> dict:
        out = {}
        for k in keys:
            p = self.lookup(k)
            if p is not None:
                out[k] = simplify(p.value)
        if self.extras:   # achievement save sitting next to the slot save
            names = {"EndingLeave": "Leave", "EndingMaria": "Maria", "EndingInWater": "In Water"}
            out["AlreadySeenEndings"] = [n for k, n in names.items() if self.extras.get(k, 0) > 0]
            if "EndingUFO" in self.extras:
                out["UFOEnding"] = self.extras["EndingUFO"] > 0
        return out


def name_matches(actual: str, key: str) -> bool:
    """UE blueprint vars are often 'Name_<idx>_<GUID>'; accept those too."""
    if actual == key:
        return True
    return actual.startswith(key + "_") and re.fullmatch(r"\d+(_[0-9A-Fa-f]{32})?", actual[len(key) + 1:]) is not None


def simplify(v):
    """Reduce parsed values to simple python values for scoring."""
    if isinstance(v, dict) and set(v) == {"value"}:
        return simplify(v["value"])
    if isinstance(v, list):
        return [simplify(x) for x in v]
    if isinstance(v, tuple) and len(v) == 2:
        return (simplify(v[0]), simplify(v[1]))
    return v


# ------------------------------------------------------------------ reader
class Reader:
    def __init__(self, data: bytes, pos: int = 0):
        self.d, self.p = data, pos

    def need(self, n):
        if n < 0 or self.p + n > len(self.d):
            raise SaveError(f"Unexpected end of data at 0x{self.p:X}")

    def raw(self, n):
        self.need(n)
        b = self.d[self.p:self.p + n]
        self.p += n
        return b

    def u8(self): return self.raw(1)[0]
    def i16(self): return struct.unpack("<h", self.raw(2))[0]
    def u16(self): return struct.unpack("<H", self.raw(2))[0]
    def i32(self): return struct.unpack("<i", self.raw(4))[0]
    def u32(self): return struct.unpack("<I", self.raw(4))[0]
    def i64(self): return struct.unpack("<q", self.raw(8))[0]
    def u64(self): return struct.unpack("<Q", self.raw(8))[0]
    def f32(self): return struct.unpack("<f", self.raw(4))[0]
    def f64(self): return struct.unpack("<d", self.raw(8))[0]

    def guid(self):
        b = self.raw(16)
        return b.hex().upper()

    def fstring(self) -> str:
        n = self.i32()
        if n == 0:
            return ""
        if abs(n) > 1_000_000:
            raise SaveError(f"Implausible string length {n} at 0x{self.p - 4:X}")
        if n < 0:
            b = self.raw(-n * 2)
            return b.decode("utf-16-le", "replace").rstrip("\x00")
        b = self.raw(n)
        return b.decode("utf-8", "replace").rstrip("\x00")


# ------------------------------------------------------------ container
def parse_sh2_container(data: bytes):
    """SH2 Remake slot saves (SaveGameData_N.sav): a small custom header
    (slot type, save-point name) followed by a 'YDBx' block:
        'YDBx' | u32 compressed size | u32 uncompressed size | zlib stream (-> GVAS)
    Returns (gvas_bytes, meta) or None."""
    i = data.find(b"YDBx", 0, 1024)
    if i < 0 or i + 12 > len(data):
        return None
    csize, usize = struct.unpack_from("<II", data, i + 4)
    try:
        out = zlib.decompress(data[i + 12:i + 12 + csize] if csize else data[i + 12:])
    except zlib.error:
        try:
            out = zlib.decompressobj().decompress(data[i + 12:])
        except zlib.error:
            return None
    if out[:4] != b"GVAS":
        return None
    strings = [m.group().decode("ascii") for m in re.finditer(rb"[\x20-\x7e]{4,}", data[:i])]
    meta = {"HeaderStrings": strings, "CompressedSize": csize, "UncompressedSize": usize,
            "UncompressedMatches": len(out) == usize}
    if len(strings) >= 2:
        stype = next((s for s in strings if s in ("SavePoint", "Autosave")), strings[-2])
        meta["SaveType"], meta["SavePoint"] = stype, strings[-1]
    marker = data.rfind(b"\x01\x00\xad\xde", 0, i)
    if marker >= 0 and marker + 12 <= i:
        ticks = struct.unpack_from("<q", data, marker + 4)[0]
        if 0 <= ticks < 10**14:
            meta["PlaytimeSeconds"] = round(ticks / 1e7, 2)
    return out, meta


def decompress_container(data: bytes):
    """Return (gvas_bytes, container_description)."""
    if data[:4] == b"GVAS":
        return data, "raw GVAS"
    sh2 = parse_sh2_container(data)
    if sh2:
        return sh2[0], "SH2 slot container (YDBx + zlib)"
    idx = data.find(b"GVAS", 0, 256)
    if idx > 0:
        return data[idx:], f"GVAS at offset 0x{idx:X} (wrapped)"
    for wbits, label in ((15, "zlib"), (31, "gzip"), (-15, "raw deflate")):
        for off in (0, 4, 8, 12, 16, 20, 24, 32):
            try:
                out = zlib.decompressobj(wbits).decompress(data[off:])
            except zlib.error:
                continue
            if out[:4] == b"GVAS":
                return out, f"{label}-compressed (offset {off})"
            i = out.find(b"GVAS", 0, 256)
            if i >= 0:
                return out[i:], f"{label}-compressed (offset {off}), GVAS at +{i}"
    return None, "unknown (possibly Oodle-compressed or not a GVAS file)"


# ------------------------------------------------------------ properties
SIMPLE_STRUCTS = {
    "Vector": "<ddd", "Vector3f": "<fff", "Rotator": "<ddd", "Quat": "<dddd",
    "Vector2D": "<dd", "LinearColor": "<ffff", "Color": "<BBBB",
    "DateTime": "<q", "Timespan": "<q", "IntPoint": "<ii",
}


class GvasParser:
    def __init__(self, data: bytes):
        self.data = data
        self.r = Reader(data)
        self.props: list = []
        self.errors: list = []
        self.header: dict = {}

    # ---- header
    def parse_header(self):
        r = self.r
        if r.raw(4) != b"GVAS":
            raise SaveError("Missing GVAS magic")
        h = self.header
        h["SaveGameVersion"] = r.i32()
        h["PackageVersionUE4"] = r.i32()
        if h["SaveGameVersion"] >= 3:
            h["PackageVersionUE5"] = r.i32()
        h["EngineVersion"] = f"{r.u16()}.{r.u16()}.{r.u16()}"
        h["EngineChangelist"] = r.u32()
        h["EngineBranch"] = r.fstring()
        h["CustomVersionFormat"] = r.i32()
        n = r.i32()
        if not 0 <= n < 10000:
            raise SaveError("Bad custom version count")
        cv = []
        for _ in range(n):
            cv.append((r.guid(), r.i32()))
        h["CustomVersions"] = cv
        h["SaveGameClass"] = r.fstring()
        h["PropertiesStartOffset"] = r.p

    def parse(self):
        self.parse_header()
        try:
            self.read_properties(self.r, "")
        except SaveError as e:
            self.errors.append(str(e))
        except Exception as e:  # noqa
            self.errors.append(f"{type(e).__name__}: {e}")
        return self

    # ---- property list
    def read_properties(self, r: Reader, path: str, out=None):
        result = {}
        while r.p < len(r.d):
            start = r.p
            name = r.fstring()
            if name == "None" or name == "":
                break
            ptype = r.fstring()
            size = r.i64()
            if size < 0 or size > len(r.d):
                raise SaveError(f"Bad property size {size} for '{name}' at 0x{start:X}")
            prop = self.read_property_body(r, name, ptype, size, start, path)
            result[name] = prop.value
        return result

    def read_property_body(self, r: Reader, name, ptype, size, start, path) -> Prop:
        full = f"{path}/{name}" if path else name
        extra = ""
        try:
            if ptype == "BoolProperty":
                v = bool(r.u8()); r.u8()
                end = r.p
            else:
                if ptype == "StructProperty":
                    extra = r.fstring(); r.guid()
                elif ptype in ("ByteProperty", "EnumProperty"):
                    extra = r.fstring()
                elif ptype in ("ArrayProperty", "SetProperty"):
                    extra = r.fstring()
                elif ptype == "MapProperty":
                    extra = r.fstring() + "," + r.fstring()
                r.u8()  # has-guid flag
                body = r.p
                end = body + size
                if end > len(r.d):
                    raise SaveError(f"Property '{name}' overruns file")
                v = self.read_value(r, ptype, extra, size, end, full, name)
        except Exception as e:  # noqa
            self.errors.append(f"{full} ({ptype}) @0x{start:X}: {e}")
            v = None
            end = None
        prop = Prop(name, ptype, v, start, path, extra)
        self.props.append(prop)
        # always resync to declared end for non-bool types
        if end is not None and ptype != "BoolProperty":
            r.p = end
        elif end is None:
            # error while parsing: try to skip using the declared size is impossible
            # without knowing header length, so re-raise so the caller stops.
            raise SaveError(f"Could not recover after '{name}'")
        return prop

    def read_value(self, r: Reader, ptype, extra, size, end, full, name):
        if ptype == "IntProperty": return r.i32()
        if ptype == "UInt32Property": return r.u32()
        if ptype == "Int64Property": return r.i64()
        if ptype == "UInt64Property": return r.u64()
        if ptype == "Int16Property": return r.i16()
        if ptype == "UInt16Property": return r.u16()
        if ptype == "Int8Property": return struct.unpack("<b", r.raw(1))[0]
        if ptype == "FloatProperty": return r.f32()
        if ptype == "DoubleProperty": return r.f64()
        if ptype in ("StrProperty", "NameProperty", "SoftObjectProperty", "ObjectProperty"):
            return r.fstring()
        if ptype == "EnumProperty": return r.fstring()
        if ptype == "ByteProperty":
            if extra in ("None", ""):
                return r.u8()
            return r.fstring() if size != 1 else r.u8()
        if ptype == "StructProperty":
            return self.read_struct(r, extra, full, end)
        if ptype == "ArrayProperty":
            return self.read_array(r, extra, end, full)
        if ptype == "SetProperty":
            r.i32()
            n = r.i32()
            return [self.read_element(r, extra, full, None) for _ in range(n)]
        if ptype == "MapProperty":
            kt, vt = extra.split(",")
            r.i32()
            n = r.i32()
            out = []
            for _ in range(n):
                k = self.read_element(r, kt, full, None)
                v = self.read_element(r, vt, full, None)
                out.append((k, v))
            return out
        # unknown (TextProperty etc.): keep raw bytes
        return r.raw(size)

    def read_struct(self, r, stype, full, end):
        fmt = SIMPLE_STRUCTS.get(stype)
        if fmt:
            vals = struct.unpack(fmt, r.raw(struct.calcsize(fmt)))
            return list(vals)
        if stype == "Guid":
            return r.guid()
        return self.read_properties(r, full)

    def read_element(self, r, etype, full, struct_type):
        """Element inside array/map/set (no per-element headers)."""
        if etype == "BoolProperty": return bool(r.u8())
        if etype == "IntProperty": return r.i32()
        if etype == "UInt32Property": return r.u32()
        if etype == "Int64Property": return r.i64()
        if etype == "FloatProperty": return r.f32()
        if etype == "DoubleProperty": return r.f64()
        if etype in ("StrProperty", "NameProperty", "EnumProperty", "ObjectProperty", "SoftObjectProperty"):
            return r.fstring()
        if etype == "ByteProperty": return r.u8()
        if etype == "StructProperty":
            if struct_type and struct_type in SIMPLE_STRUCTS:
                return self.read_struct(r, struct_type, full, None)
            if struct_type == "Guid":
                return r.guid()
            return self.read_properties(r, full)
        raise SaveError(f"Unsupported element type {etype}")

    def read_array(self, r, inner, end, full):
        n = r.i32()
        if n < 0 or n > 5_000_000:
            raise SaveError(f"Bad array count {n}")
        if inner == "StructProperty":
            r.fstring(); r.fstring(); r.i64()      # prop name, type, size
            stype = r.fstring(); r.guid(); r.u8()
            return [self.read_element(r, "StructProperty", full, stype) for _ in range(n)]
        if inner == "ByteProperty":
            return list(r.raw(n))
        return [self.read_element(r, inner, full, None) for _ in range(n)]


# ------------------------------------------------------------ fallback scan
_ASCII_RE = re.compile(rb"[\x20-\x7e]{4,}")
_UTF16_RE = re.compile(rb"(?:[\x20-\x7e]\x00){4,}")


def extract_strings(data: bytes, limit=200_000):
    out = []
    for m in _ASCII_RE.finditer(data):
        out.append((m.start(), "ascii", m.group().decode("ascii")))
        if len(out) >= limit:
            break
    for m in _UTF16_RE.finditer(data):
        out.append((m.start(), "utf16", m.group().decode("utf-16-le")))
        if len(out) >= limit * 2:
            break
    out.sort()
    return out


def hexdump(data: bytes, off: int, before=16, after=64):
    a, b = max(0, off - before), min(len(data), off + after)
    chunk = data[a:b]
    hx = " ".join(f"{x:02X}" for x in chunk)
    asc = "".join(chr(x) if 32 <= x < 127 else "." for x in chunk)
    return hx, asc


def try_decode_at(data: bytes, name_off: int, enc: str) -> Optional[Prop]:
    """Given the byte offset of a matched name, try to decode a property whose
    FString name starts 4 bytes earlier (ASCII) / 4 bytes earlier (UTF-16)."""
    start = name_off - 4
    if start < 0:
        return None
    try:
        gp = GvasParser(data)
        gp.r.p = start
        r = gp.r
        name = r.fstring()
        if name in ("", "None"):
            return None
        ptype = r.fstring()
        if not ptype.endswith("Property"):
            return None
        size = r.i64()
        if size < 0 or size > 1 << 20:
            return None
        prop = gp.read_property_body(r, name, ptype, size, start, "")
        return prop if prop.value is not None or ptype == "BoolProperty" else None
    except Exception:  # noqa
        return None


def scan_keys(data: bytes, keys) -> list:
    hits = []
    for key in keys:
        for enc, pat in (("ascii", key.encode("ascii")), ("utf16", key.encode("utf-16-le"))):
            pos = 0
            while True:
                i = data.find(pat, pos)
                if i < 0:
                    break
                pos = i + 1
                hx, asc = hexdump(data, i)
                hits.append(ScanHit(key, i, enc, hx, asc, try_decode_at(data, i, enc)))
    hits.sort(key=lambda h: h.offset)
    return hits


# ------------------------------------------------------------ SH2 EndingsComponent
# In real SH2 Remake saves the ending factors are NOT stored under their
# property names. They live in the serialized "EndingsComponent" as 21
# consecutive property lists (one per factor, in a fixed engine order). Each list
# holds a single "Value" property (Enum/Bool/Int/Float) or is empty ("None")
# when the factor is still at its default.
#
# Enum slots self-identify through their enum type
# (ESH<Factor>EndingFactorValue) so they are matched by name, independent of
# position. Confirmed enum slot positions in real saves:
#   1: WoodsideCoinPuzzle
#   5: PrisonGallowPuzzle
#   6: HotelOWMirrorPuzzle
#   7: HotelFWPyramidHeadBossAftermath
#  14: PyramidHeadBossFightOutcome
#
# Bool/Int/Float slots carry no name, so they are mapped by position below
# (all 20 factor positions 1..20 confirmed against UE4SS EndingsComponent layout
# and real save diffs).
ENDING_SLOT_COUNT = 21
SLOT_MAP = {
    # slot (1-based): (property name, confidence)
    2: ("CityOWNeelysBarMessage", "confirmed"),                # BoolProperty
    3: ("PlaythroughStompedDeadEnemies", "confirmed"),         # IntProperty
    4: ("AngelasKnifeInvestigation", "confirmed"),             # IntProperty
    8: ("HotelFWListenedSickbedConversation", "confirmed"),    # BoolProperty
    9: ("WestCityFWInteractedAllAtHeavensNight", "confirmed"), # BoolProperty
    10: ("WestCityFWMariaRedirectionsComments", "confirmed"),  # IntProperty
    11: ("WestCityFWMariaInteractions", "confirmed"),          # BoolProperty
    12: ("HospitalFWLyingMariaInteractions", "confirmed"),     # BoolProperty
    13: ("LabyrinthMariaRooms", "confirmed"),                  # BoolProperty
    15: ("HotelFWKilledAllDefenselessEnemies", "confirmed"),   # BoolProperty
    16: ("PlaythroughKilledEnemies", "confirmed"),             # IntProperty
    17: ("MaryItemsInvestigation", "confirmed"),               # IntProperty
    18: ("PlaythroughMariaReceivedDamage", "confirmed"),       # IntProperty / FloatProperty
    19: ("PlaythroughHealingExcess", "confirmed"),             # IntProperty
    20: ("PlaythroughBadHealth", "confirmed"),                 # FloatProperty
}
_ENUM_NAME_RE = re.compile(r"^ESH(.+)EndingFactorValue$")


def extract_ending_slots(gvas: bytes, known_names=()) -> tuple:
    """Return (props, notes) for the EndingsComponent of a real SH2 save."""
    notes = []
    key = b"EndingsComponent"
    i = gvas.find(struct.pack("<i", len(key) + 1) + key + b"\x00")
    if i < 0:
        return [], ["EndingsComponent not found"]
    none_tok = struct.pack("<i", 5) + b"None\x00"
    n = gvas.find(none_tok, i)
    if n < 0:
        return [], ["EndingsComponent property terminator not found"]
    gp = GvasParser(gvas)
    r = gp.r
    r.p = n + len(none_tok) + 4 + 4        # component 'None' + trailer + subobject header dword
    props = []
    for slot in range(1, ENDING_SLOT_COUNT + 1):
        start = r.p
        if r.p + 4 > len(gvas):
            break
        slen = struct.unpack_from("<i", gvas, r.p)[0]
        if slen <= 0 or slen > 64 or r.p + 4 + slen > len(gvas):
            break
        if gvas[r.p + 4:r.p + 3 + slen] not in (b"Value", b"None"):
            break
        try:
            d = gp.read_properties(r, "EndingsComponent")
            r.p += 4
        except Exception as e:  # noqa
            notes.append(f"slot {slot}: {type(e).__name__}: {e}")
            break
        inner = gp.props[-1] if (d and gp.props and gp.props[-1].name == "Value") else None
        if inner is None:
            continue
        name, conf = None, ""
        if inner.type == "EnumProperty":
            m = _ENUM_NAME_RE.match(inner.extra or "")
            if m:
                name, conf = m.group(1), "confirmed (enum type)"
        elif slot in SLOT_MAP:
            name, conf = SLOT_MAP[slot]
        if name is None:
            name, conf = f"UnmappedEndingSlot{slot}", "unmapped"
            notes.append(f"slot {slot} holds {inner.type} value {inner.value!r} but is not mapped to a factor")
        props.append(Prop(name, inner.type, inner.value, start, "EndingsComponent",
                          f"slot {slot}; {conf}" + (f"; {inner.extra}" if inner.extra else "")))
    return props, notes


def read_uca_endings(path: str) -> dict:
    """Read-only look at a sibling UcaSave.sav (achievement save) for seen endings."""
    import os
    out = {}
    try:
        with open(path, "rb") as f:
            d = f.read()
    except OSError:
        return out
    for key in ("EndingLeave", "EndingMaria", "EndingInWater", "EndingRebirth", "EndingDog", "EndingUFO"):
        tok = struct.pack("<i", len(key) + 1) + key.encode() + b"\x00"
        i = d.find(tok)
        if i < 0:
            continue
        j = i + len(tok)                       # name appears twice (id, id) then u32 progress
        if d[j:j + len(tok)] == tok:
            j += len(tok)
        if j + 4 <= len(d):
            out[key] = struct.unpack_from("<I", d, j)[0]
    return out


def read_persistent_endings(path: str) -> dict:
    """Read-only look at a sibling PersistentData.sav for bHasSeen*Ending flags."""
    out = {}
    try:
        with open(path, "rb") as f:
            d = f.read()
    except OSError:
        return out
    gvas, _ = decompress_container(d)
    if not gvas:
        return out
    try:
        gp = GvasParser(gvas).parse()
    except Exception:  # noqa
        return out
    mapping = {
        "bHasSeenLeaveEnding": "EndingLeave",
        "bHasSeenMariaEnding": "EndingMaria",
        "bHasSeenInWaterEnding": "EndingInWater",
        "bHasSeenRebirthEnding": "EndingRebirth",
        "bHasSeenDogEnding": "EndingDog",
        "bHasSeenUFOEnding": "EndingUFO",
    }
    for p in gp.props:
        if p.name in mapping and isinstance(p.value, bool):
            out[mapping[p.name]] = 1 if p.value else 0
    return out


EXTRA_SCAN_KEYS = ["EndingsComponent", "EndingFactorValue", "SeenEndings", "ESHEndingType"]


# ------------------------------------------------------------ public API
def load_save(path: str, keys) -> ParsedSave:
    """Open read-only, parse, and fall back to scanning. Raises SaveError."""
    import os
    if not path or not os.path.isfile(path):
        raise SaveError(f"File not found:\n{path}")
    try:
        with open(path, "rb") as f:   # strictly read-only
            data = f.read()
    except PermissionError:
        raise SaveError("The file is locked or access was denied. The game may be writing it; try again in a moment.")
    except OSError as e:
        raise SaveError(f"Could not read the file: {e}")
    if len(data) < 16:
        raise SaveError("The file is empty or too small to be a save file.")

    ps = ParsedSave(path=path, size=len(data))
    sh2 = parse_sh2_container(data)
    if sh2:
        gvas, container, ps.meta = sh2[0], "SH2 slot container (YDBx + zlib)", sh2[1]
    else:
        gvas, container = decompress_container(data)
    ps.container = container
    scan_data = gvas if gvas is not None else data
    ps.data_len = len(scan_data)
    if gvas is not None:
        try:
            gp = GvasParser(gvas).parse()
            ps.header, ps.props, ps.parse_errors = gp.header, gp.props, gp.errors
        except SaveError as e:
            ps.parse_errors.append(f"Header: {e}")
        except Exception as e:  # noqa
            ps.parse_errors.append(f"Header: {type(e).__name__}: {e}")
        try:
            slot_props, notes = extract_ending_slots(gvas)
            ps.props.extend(slot_props)
            ps.slot_notes = notes
        except Exception as e:  # noqa
            ps.slot_notes.append(f"EndingsComponent decode failed: {type(e).__name__}: {e}")
        # sibling achievement / persistent save -> seen endings (read-only)
        save_dir = os.path.dirname(path)
        uca = read_uca_endings(os.path.join(save_dir, "UcaSave.sav"))
        pers = read_persistent_endings(os.path.join(save_dir, "PersistentData.sav"))
        merged = dict(uca)
        for k, v in pers.items():
            merged[k] = max(merged.get(k, 0), v)
        ps.extras = merged
    else:
        ps.parse_errors.append("Not a readable GVAS container; only the raw fallback scan was run.")
    # Fallback scan always runs so the debug tab is populated
    ps.hits = scan_keys(scan_data, list(keys) + EXTRA_SCAN_KEYS)
    ps.strings = extract_strings(scan_data)
    if gvas is None and not ps.hits:
        raise SaveError("This does not look like a Silent Hill 2 GVAS save (corrupted or unsupported compression).")
    return ps
