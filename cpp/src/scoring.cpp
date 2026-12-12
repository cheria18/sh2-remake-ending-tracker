#include "scoring.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace sh2 {

namespace {

std::string trim_ascii(std::string_view sv) {
    size_t a = 0;
    size_t b = sv.size();
    while (a < b && std::isspace(static_cast<unsigned char>(sv[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1]))) --b;
    return std::string(sv.substr(a, b - a));
}

std::string lower_ascii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string value_to_plain_string(const PropValue& v) {
    if (v.is_string()) return std::get<std::string>(v.data);
    if (v.is_bool()) return std::get<bool>(v.data) ? "True" : "False";
    if (v.is_int()) return std::to_string(std::get<int64_t>(v.data));
    if (v.is_uint()) return std::to_string(std::get<uint64_t>(v.data));
    if (v.is_double()) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.12g", std::get<double>(v.data));
        return buf;
    }
    return repr_value(v);
}

std::string fmt_2f(double x) {
    // Round half-to-even at 2 decimal places to match Python f"{x:.2f}"
    double r = std::nearbyint(x * 100.0) / 100.0;
    if (r == 0.0) r = 0.0; // avoid "-0.00"
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.2f", r);
    return buf;
}

using NumRuleList = std::vector<std::pair<std::function<bool(double)>, std::map<std::string, int>>>;

std::function<std::map<std::string, int>(const PropValue&)> make_num_rule(NumRuleList rules) {
    return [rules = std::move(rules)](const PropValue& v) -> std::map<std::string, int> {
        std::map<std::string, int> out;
        auto n = as_number(v);
        if (!n.has_value()) return out;
        for (const auto& [pred, deltas] : rules) {
            if (pred(*n)) {
                for (const auto& [k, x] : deltas) {
                    out[k] += x;
                }
            }
        }
        return out;
    };
}

std::function<std::map<std::string, int>(const PropValue&)> make_bool_rule(std::map<std::string, int> d) {
    return [d = std::move(d)](const PropValue& v) -> std::map<std::string, int> {
        if (!v.is_none() && to_bool(v)) {
            return d;
        }
        return {};
    };
}

using EnumRuleList = std::vector<std::pair<std::vector<std::string>, std::map<std::string, int>>>;

std::function<std::map<std::string, int>(const PropValue&)> make_enum_rule(EnumRuleList mapping) {
    return [mapping = std::move(mapping)](const PropValue& v) -> std::map<std::string, int> {
        std::string t = enum_tail(v);
        if (t.empty()) return {};
        for (const auto& [tokens, deltas] : mapping) {
            for (const auto& tok : tokens) {
                if (t.find(tok) != std::string::npos) {
                    return deltas;
                }
            }
        }
        return {};
    };
}

void flatten_seen_values(const PropValue& v, std::vector<std::string>& out) {
    if (v.is_none()) return;
    if (v.is_array()) {
        for (const auto& x : std::get<PropArray>(v.data)) {
            flatten_seen_values(x, out);
        }
    } else if (v.is_map()) {
        for (const auto& [k, val] : std::get<PropMap>(v.data)) {
            if (val.is_bool() && !std::get<bool>(val.data)) {
                continue;
            }
            flatten_seen_values(k, out);
        }
    } else {
        out.push_back(value_to_plain_string(v));
    }
}

} // namespace

const std::vector<std::string>& get_endings() {
    static const std::vector<std::string> kEndings = {LEAVE, MARIA, WATER};
    return kEndings;
}

const std::map<std::string, int>& get_base_points() {
    static const std::map<std::string, int> kBase = {
        {LEAVE, 5},
        {MARIA, 3},
        {WATER, 2},
    };
    return kBase;
}

const std::vector<std::string>& get_info_props() {
    static const std::vector<std::string> kInfo = {
        "AlreadySeenEndings", "UFOEnding", "BlissEnding"};
    return kInfo;
}

const std::vector<Factor>& get_factors() {
    static const std::vector<Factor> kFactors = {
        Factor{
            "PlaythroughHealingExcess", "Healing Excess", "counter",
            "Total health restored beyond max HP. Over-heal with items (e.g. use drinks/syringes at near-full health) to reach 600.",
            ">= 600 -> Leave +1",
            make_num_rule({{[](double n) { return n >= 600.0; }, {{LEAVE, 1}}}}),
            600.0, "number"},
        Factor{
            "PlaythroughBadHealth", "Time at Bad Health", "counter",
            "Weighted low-health score. Accumulates rapidly only at critical near-death HP (<20 HP, pulsing cross); red vignette at ~20+ HP barely adds to it.",
            "> 100.00 -> In Water +1",
            make_num_rule({{[](double n) { return n > 100.0; }, {{WATER, 1}}}}),
            100.0, "number"},
        Factor{
            "PlaythroughKilledEnemies", "Enemies Killed", "counter",
            "Total enemies killed. Few kills (<=150) favor Leave; many (>350) favor In Water.",
            "<= 150 -> Leave +1; > 350 -> In Water +1",
            make_num_rule({
                {[](double n) { return n <= 150.0; }, {{LEAVE, 1}}},
                {[](double n) { return n > 350.0; }, {{WATER, 1}}},
            }),
            350.0, "number"},
        Factor{
            "PlaythroughStompedDeadEnemies", "Stomped Dead Enemies", "counter",
            "Stomping downed enemies. More than 30 stomps favors In Water; avoid stomping.",
            "> 30 -> In Water +1",
            make_num_rule({{[](double n) { return n > 30.0; }, {{WATER, 1}}}}),
            30.0, "number"},
        Factor{
            "MaryItemsInvestigation", "Mary Items Investigated", "counter",
            "Examine Mary-related items (letters, photos, etc.). 3 or more gives Leave and In Water +1.",
            ">= 3 -> Leave +1, In Water +1",
            make_num_rule({{[](double n) { return n >= 3.0; }, {{LEAVE, 1}, {WATER, 1}}}}),
            3.0, "number"},
        Factor{
            "AngelasKnifeInvestigation", "Angela's Knife Inspections", "counter",
            "Number of times Angela's knife was inspected. 3 or more inspections favors In Water.",
            ">= 3 -> In Water +1",
            make_num_rule({{[](double n) { return n >= 3.0; }, {{WATER, 1}}}}),
            3.0, "number"},
        Factor{
            "PlaythroughMariaReceivedDamage", "Damage Maria Received", "counter",
            "Damage taken by Maria. Protect her; over 50 is a Maria penalty.",
            "> 50 -> Maria -1",
            make_num_rule({{[](double n) { return n > 50.0; }, {{MARIA, -1}}}}),
            50.0, "number"},
        Factor{
            "WestCityFWMariaRedirectionsComments", "Maria Redirection Comments (West City)", "counter",
            "Maria's comments when you wander off the path in West Town. 7+ is a penalty to In Water and Leave.",
            ">= 7 -> In Water -1, Leave -1",
            make_num_rule({{[](double n) { return n >= 7.0; }, {{WATER, -1}, {LEAVE, -1}}}}),
            7.0, "number"},

        Factor{
            "WoodsideCoinPuzzle", "Woodside Apartments Coin Puzzle", "story",
            "Coin chosen in the Woodside puzzle. Man -> In Water; Woman -> Maria; Snake -> Leave.",
            "Man: Water+1 / Woman: Maria+1 / Snake: Leave+1",
            make_enum_rule({
                {{"woman"}, {{MARIA, 1}}},
                {{"man"}, {{WATER, 1}}},
                {{"snake"}, {{LEAVE, 1}}},
            }),
            std::nullopt, "enum"},
        Factor{
            "PyramidHeadBossFightOutcome", "Pyramid Head Boss Fight Outcome", "story",
            "Denied -> Leave +1; Forced -> In Water +1; Default -> no change.",
            "Denied: Leave+1 / Forced: Water+1",
            make_enum_rule({
                {{"denied"}, {{LEAVE, 1}}},
                {{"forced"}, {{WATER, 1}}},
            }),
            std::nullopt, "enum"},
        Factor{
            "WestCityFWMariaInteractions", "Maria Interactions (West City)", "story",
            "Interact with Maria's optional dialogue in West Town.",
            "True -> Maria +1",
            make_bool_rule({{MARIA, 1}}),
            std::nullopt, "bool"},
        Factor{
            "WestCityFWInteractedAllAtHeavensNight", "All Interactions at Heaven's Night", "story",
            "Interact with everything available at Heaven's Night.",
            "True -> Maria +1",
            make_bool_rule({{MARIA, 1}}),
            std::nullopt, "bool"},
        Factor{
            "HospitalFWLyingMariaInteractions", "Lying Maria Interactions (Hospital)", "story",
            "Interact with Maria while she lies in the hospital.",
            "True -> Maria +1",
            make_bool_rule({{MARIA, 1}}),
            std::nullopt, "bool"},
        Factor{
            "CityOWNeelysBarMessage", "Neely's Bar Message", "story",
            "Read the message at Neely's Bar.",
            "True -> In Water +1",
            make_bool_rule({{WATER, 1}}),
            std::nullopt, "bool"},
        Factor{
            "PrisonGallowPuzzle", "Prison Gallows Puzzle", "story",
            "Eddie or Angela representation -> Leave +1 and In Water +1; James -> Maria +1.",
            "Eddie/Angela: Leave+1, Water+1 / James: Maria+1",
            make_enum_rule({
                {{"eddie", "angela"}, {{LEAVE, 1}, {WATER, 1}}},
                {{"james"}, {{MARIA, 1}}},
            }),
            std::nullopt, "enum"},
        Factor{
            "LabyrinthMariaRooms", "Labyrinth Maria Rooms", "story",
            "Visit the Maria-related rooms in the Labyrinth.",
            "True -> Maria +1",
            make_bool_rule({{MARIA, 1}}),
            std::nullopt, "bool"},
        Factor{
            "HotelOWMirrorPuzzle", "Hotel Mirror Puzzle", "story",
            "Fresh/Ripe -> Maria +1; Rotten -> In Water +1 and Leave +1.",
            "Fresh/Ripe: Maria+1 / Rotten: Water+1, Leave+1",
            make_enum_rule({
                {{"fresh", "ripe"}, {{MARIA, 1}}},
                {{"rotten"}, {{WATER, 1}, {LEAVE, 1}}},
            }),
            std::nullopt, "enum"},
        Factor{
            "HotelFWKilledAllDefenselessEnemies", "Killed All Defenseless Enemies (Hotel)", "story",
            "Kill every defenseless enemy in the Hotel.",
            "True -> In Water +1",
            make_bool_rule({{WATER, 1}}),
            std::nullopt, "bool"},
        Factor{
            "HotelFWPyramidHeadBossAftermath", "Hotel Pyramid Head Aftermath", "story",
            "RustEgg -> In Water +1 and Leave +1; ScarletEgg -> Maria +1.",
            "RustEgg: Water+1, Leave+1 / ScarletEgg: Maria+1",
            make_enum_rule({
                {{"rust"}, {{WATER, 1}, {LEAVE, 1}}},
                {{"scarlet"}, {{MARIA, 1}}},
            }),
            std::nullopt, "enum"},
        Factor{
            "HotelFWListenedSickbedConversation", "Listened to Sickbed Conversation", "story",
            "Listen to the sickbed conversation in the Hotel.",
            "True -> In Water +1, Leave +1",
            make_bool_rule({{WATER, 1}, {LEAVE, 1}}),
            std::nullopt, "bool"},
    };
    return kFactors;
}

const std::vector<std::string>& get_ending_keys() {
    static const std::vector<std::string> kKeys = [] {
        std::vector<std::string> v;
        for (const auto& f : get_factors()) v.push_back(f.prop);
        for (const auto& ip : get_info_props()) v.push_back(ip);
        return v;
    }();
    return kKeys;
}

std::optional<double> as_number(const PropValue& v) {
    if (v.is_none()) return std::nullopt;
    if (v.is_bool()) return std::get<bool>(v.data) ? 1.0 : 0.0;
    if (v.is_int()) return static_cast<double>(std::get<int64_t>(v.data));
    if (v.is_uint()) return static_cast<double>(std::get<uint64_t>(v.data));
    if (v.is_double()) return std::get<double>(v.data);
    if (v.is_string()) {
        std::string s = trim_ascii(std::get<std::string>(v.data));
        if (s.empty()) return std::nullopt;
        char* end = nullptr;
        double val = std::strtod(s.c_str(), &end);
        if (end == s.c_str() + s.size()) {
            return val;
        }
    }
    return std::nullopt;
}

bool to_bool(const PropValue& v) {
    if (v.is_none()) return false;
    if (v.is_bool()) return std::get<bool>(v.data);
    if (v.is_int()) return std::get<int64_t>(v.data) != 0;
    if (v.is_uint()) return std::get<uint64_t>(v.data) != 0;
    if (v.is_double()) return std::get<double>(v.data) != 0.0;
    if (v.is_string()) {
        std::string s = lower_ascii(trim_ascii(std::get<std::string>(v.data)));
        return s == "true" || s == "1" || s == "yes";
    }
    if (v.is_bytes()) return !std::get<PropBytes>(v.data).empty();
    if (v.is_array()) return !std::get<PropArray>(v.data).empty();
    if (v.is_map()) return !std::get<PropMap>(v.data).empty();
    if (v.is_struct()) return !std::get<PropStruct>(v.data).empty();
    return false;
}

std::string enum_tail(const PropValue& v) {
    if (v.is_none()) return "";
    std::string s = value_to_plain_string(v);
    if (size_t p = s.rfind("::"); p != std::string::npos) {
        s = s.substr(p + 2);
    }
    if (size_t p = s.rfind('.'); p != std::string::npos) {
        s = s.substr(p + 1);
    }
    return lower_ascii(trim_ascii(s));
}

std::string format_value(const Factor& f, const PropValue& raw) {
    if (raw.is_none()) return NOT_TRIGGERED;
    if (f.kind == "number") {
        auto n_opt = as_number(raw);
        if (!n_opt.has_value()) {
            return value_to_plain_string(raw);
        }
        double n = *n_opt;
        std::string s;
        if (f.prop == "PlaythroughBadHealth") {
            s = fmt_2f(n);
        } else if (std::isfinite(n) && n >= -9e18 && n <= 9e18 &&
                   n == static_cast<double>(static_cast<int64_t>(n))) {
            s = std::to_string(static_cast<int64_t>(n));
        } else {
            s = fmt_2f(n);
        }
        if (f.target.has_value()) {
            std::string t = (f.prop == "PlaythroughBadHealth")
                                ? fmt_2f(*f.target)
                                : std::to_string(static_cast<int64_t>(*f.target));
            return s + " / " + t;
        }
        return s;
    }
    if (f.kind == "bool") {
        return to_bool(raw) ? "True" : "False";
    }
    std::string s = value_to_plain_string(raw);
    size_t pos = s.rfind("::");
    return pos == std::string::npos ? s : s.substr(pos + 2);
}

std::optional<std::set<std::string>> seen_endings_set(const std::optional<PropValue>& seen) {
    if (!seen.has_value() || seen->is_none()) {
        return std::nullopt;
    }
    std::vector<std::string> items;
    flatten_seen_values(*seen, items);
    std::set<std::string> out;
    for (const auto& it : items) {
        std::string norm;
        norm.reserve(it.size());
        for (unsigned char c : it) {
            if (c != ' ' && c != '_') {
                norm.push_back(static_cast<char>(std::tolower(c)));
            }
        }
        if (norm.find("leave") != std::string::npos) out.insert(LEAVE);
        if (norm.find("maria") != std::string::npos) out.insert(MARIA);
        if (norm.find("water") != std::string::npos) out.insert(WATER);
    }
    return out;
}

WinnerResolution resolve_winner(
    const std::map<std::string, int>& totals,
    const std::optional<PropValue>& seen) {
    const auto& priority = get_endings(); // LEAVE, MARIA, WATER
    int top = -1000000;
    for (const auto& e : priority) {
        auto it = totals.find(e);
        int val = (it != totals.end()) ? it->second : 0;
        if (val > top) top = val;
    }
    std::vector<std::string> tied;
    for (const auto& e : priority) {
        auto it = totals.find(e);
        int val = (it != totals.end()) ? it->second : 0;
        if (val == top) tied.push_back(e);
    }
    if (tied.size() == 1) {
        return {tied[0], false, tied};
    }
    auto seen_set = seen_endings_set(seen);
    std::vector<std::string> pool = tied;
    if (seen_set.has_value()) {
        std::vector<std::string> unseen;
        for (const auto& e : tied) {
            if (!seen_set->contains(e)) {
                unseen.push_back(e);
            }
        }
        if (!unseen.empty()) {
            pool = std::move(unseen);
        }
    }
    return {pool[0], true, tied};
}

ScoreResult calculate(
    const std::map<std::string, PropValue>& values,
    const std::optional<PropValue>& seen) {
    ScoreResult sr;
    sr.totals = get_base_points();

    const auto& factors = get_factors();
    sr.results.reserve(factors.size());
    for (const auto& f : factors) {
        auto it = values.find(f.prop);
        bool present = (it != values.end() && !it->second.is_none());
        PropValue raw = present ? it->second : PropValue{};
        std::map<std::string, int> deltas = present ? f.evaluator(raw) : std::map<std::string, int>{};
        for (const auto& [k, d] : deltas) {
            sr.totals[k] += d;
        }
        sr.results.push_back(FactorResult{
            f,
            raw,
            format_value(f, raw),
            std::move(deltas),
            present});
    }

    auto wr = resolve_winner(sr.totals, seen);
    sr.winner = wr.winner;
    sr.tie_break = wr.tie_break;
    sr.tied = wr.tied;

    const auto& priority = get_endings();
    sr.ranking = priority;
    std::sort(sr.ranking.begin(), sr.ranking.end(), [&](const std::string& a, const std::string& b) {
        int ta = sr.totals[a];
        int tb = sr.totals[b];
        if (ta != tb) return ta > tb;
        auto ia = std::find(priority.begin(), priority.end(), a) - priority.begin();
        auto ib = std::find(priority.begin(), priority.end(), b) - priority.begin();
        return ia < ib;
    });
    if (sr.winner != sr.ranking[0]) {
        sr.ranking.erase(std::remove(sr.ranking.begin(), sr.ranking.end(), sr.winner), sr.ranking.end());
        sr.ranking.insert(sr.ranking.begin(), sr.winner);
    }
    sr.gap = sr.totals[sr.ranking[0]] - sr.totals[sr.ranking[1]];
    return sr;
}

} // namespace sh2
