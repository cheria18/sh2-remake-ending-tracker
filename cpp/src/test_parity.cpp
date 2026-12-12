// Console differential parity runner for parser.cpp + scoring.cpp.
// Usage:
//   test_parity.exe <path-to-file.sav>
//   test_parity.exe --builtin-cases

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>

#include "parser.hpp"
#include "scoring.hpp"

#include <cmath>
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>

namespace {

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
    return out;
}

std::string json_num(double d) {
    if (!std::isfinite(d)) return "null";
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.17g", d);
    return buf;
}

std::string prop_value_to_json(const sh2::PropValue& v) {
    if (v.is_none()) return "null";
    if (v.is_bool()) return std::get<bool>(v.data) ? "true" : "false";
    if (v.is_int()) return std::to_string(std::get<int64_t>(v.data));
    if (v.is_uint()) return std::to_string(std::get<uint64_t>(v.data));
    if (v.is_double()) return json_num(std::get<double>(v.data));
    if (v.is_string()) return json_escape(std::get<std::string>(v.data));
    if (v.is_array()) {
        const auto& arr = std::get<sh2::PropArray>(v.data);
        std::string s = "[";
        for (size_t i = 0; i < arr.size(); ++i) {
            if (i) s += ",";
            s += prop_value_to_json(arr[i]);
        }
        s += "]";
        return s;
    }
    if (v.is_map()) {
        const auto& mp = std::get<sh2::PropMap>(v.data);
        std::string s = "[";
        for (size_t i = 0; i < mp.size(); ++i) {
            if (i) s += ",";
            s += "[" + prop_value_to_json(mp[i].first) + "," + prop_value_to_json(mp[i].second) + "]";
        }
        s += "]";
        return s;
    }
    if (v.is_struct()) {
        const auto& st = std::get<sh2::PropStruct>(v.data);
        std::string s = "{";
        for (size_t i = 0; i < st.size(); ++i) {
            if (i) s += ",";
            s += json_escape(st[i].first) + ":" + prop_value_to_json(st[i].second);
        }
        s += "}";
        return s;
    }
    return "null";
}

std::string score_result_to_json(const sh2::ScoreResult& sr) {
    std::ostringstream os;
    os << "{";
    os << "\"totals\":{";
    bool first = true;
    for (const auto& [k, v] : sr.totals) {
        if (!first) os << ",";
        first = false;
        os << json_escape(k) << ":" << v;
    }
    os << "},";
    os << "\"winner\":" << json_escape(sr.winner) << ",";
    os << "\"tie_break\":" << (sr.tie_break ? "true" : "false") << ",";
    os << "\"tied\":[";
    for (size_t i = 0; i < sr.tied.size(); ++i) {
        if (i) os << ",";
        os << json_escape(sr.tied[i]);
    }
    os << "],";
    os << "\"gap\":" << sr.gap << ",";
    os << "\"ranking\":[";
    for (size_t i = 0; i < sr.ranking.size(); ++i) {
        if (i) os << ",";
        os << json_escape(sr.ranking[i]);
    }
    os << "],";
    os << "\"factors\":[";
    for (size_t i = 0; i < sr.results.size(); ++i) {
        if (i) os << ",";
        const auto& fr = sr.results[i];
        os << "{";
        os << "\"prop\":" << json_escape(fr.factor.prop) << ",";
        os << "\"name\":" << json_escape(fr.factor.name) << ",";
        os << "\"group\":" << json_escape(fr.factor.group) << ",";
        os << "\"kind\":" << json_escape(fr.factor.kind) << ",";
        os << "\"threshold_text\":" << json_escape(fr.factor.threshold_text) << ",";
        os << "\"present\":" << (fr.present ? "true" : "false") << ",";
        os << "\"raw\":" << prop_value_to_json(fr.raw) << ",";
        os << "\"display_value\":" << json_escape(fr.display_value) << ",";
        os << "\"deltas\":{";
        bool df = true;
        for (const auto& [dk, dv] : fr.deltas) {
            if (!df) os << ",";
            df = false;
            os << json_escape(dk) << ":" << dv;
        }
        os << "}";
        os << "}";
    }
    os << "]}";
    return os.str();
}

int run_builtin_cases() {
    using sh2::PropValue;
    using sh2::PropArray;
    struct Case {
        const char* id;
        std::map<std::string, PropValue> values;
        std::optional<PropValue> seen;
    };

    auto seen_list = [](std::initializer_list<const char*> items) -> PropValue {
        PropArray a;
        for (const char* s : items) a.emplace_back(std::string(s));
        return PropValue(std::move(a));
    };

    std::vector<Case> cases = {
        {"empty", {}, std::nullopt},
        {"kills_150", {{"PlaythroughKilledEnemies", PropValue(150)}}, std::nullopt},
        {"kills_151", {{"PlaythroughKilledEnemies", PropValue(151)}}, std::nullopt},
        {"kills_350", {{"PlaythroughKilledEnemies", PropValue(350)}}, std::nullopt},
        {"kills_351", {{"PlaythroughKilledEnemies", PropValue(351)}}, std::nullopt},
        {"heal_600", {{"PlaythroughHealingExcess", PropValue(600)}}, std::nullopt},
        {"heal_599_9", {{"PlaythroughHealingExcess", PropValue(599.9)}}, std::nullopt},
        {"bad_health_100", {{"PlaythroughBadHealth", PropValue(100.0)}}, std::nullopt},
        {"bad_health_100_01", {{"PlaythroughBadHealth", PropValue(100.01)}}, std::nullopt},
        {"stomp_30", {{"PlaythroughStompedDeadEnemies", PropValue(30)}}, std::nullopt},
        {"stomp_31", {{"PlaythroughStompedDeadEnemies", PropValue(31)}}, std::nullopt},
        {"knife_2", {{"AngelasKnifeInvestigation", PropValue(2)}}, std::nullopt},
        {"knife_3", {{"AngelasKnifeInvestigation", PropValue(3)}}, std::nullopt},
        {"mary_2", {{"MaryItemsInvestigation", PropValue(2)}}, std::nullopt},
        {"mary_3", {{"MaryItemsInvestigation", PropValue(3)}}, std::nullopt},
        {"maria_dmg_50", {{"PlaythroughMariaReceivedDamage", PropValue(50)}}, std::nullopt},
        {"maria_dmg_51", {{"PlaythroughMariaReceivedDamage", PropValue(51)}}, std::nullopt},
        {"redir_6", {{"WestCityFWMariaRedirectionsComments", PropValue(6)}}, std::nullopt},
        {"redir_7", {{"WestCityFWMariaRedirectionsComments", PropValue(7)}}, std::nullopt},
        {"enums_1", {
            {"WoodsideCoinPuzzle", PropValue("EWoodsideCoin::Man")},
            {"PyramidHeadBossFightOutcome", PropValue("Denied")},
            {"PrisonGallowPuzzle", PropValue("Eddie")},
            {"HotelOWMirrorPuzzle", PropValue("Rotten")},
            {"HotelFWPyramidHeadBossAftermath", PropValue("RustEgg")},
        }, std::nullopt},
        {"enums_2", {
            {"WoodsideCoinPuzzle", PropValue("NewEnumerator_Woman")},
            {"PyramidHeadBossFightOutcome", PropValue("Forced")},
            {"PrisonGallowPuzzle", PropValue("James")},
            {"HotelOWMirrorPuzzle", PropValue("Fresh")},
            {"HotelFWPyramidHeadBossAftermath", PropValue("ScarletEgg")},
        }, std::nullopt},
        {"enums_3", {
            {"WoodsideCoinPuzzle", PropValue("Snake")},
            {"PyramidHeadBossFightOutcome", PropValue("Default")},
            {"PrisonGallowPuzzle", PropValue("Angela")},
            {"HotelOWMirrorPuzzle", PropValue("Ripe")},
        }, std::nullopt},
        {"all_bools_true", {
            {"WestCityFWMariaInteractions", PropValue(true)},
            {"WestCityFWInteractedAllAtHeavensNight", PropValue(true)},
            {"HospitalFWLyingMariaInteractions", PropValue(true)},
            {"LabyrinthMariaRooms", PropValue(true)},
            {"CityOWNeelysBarMessage", PropValue(true)},
            {"HotelFWKilledAllDefenselessEnemies", PropValue(true)},
            {"HotelFWListenedSickbedConversation", PropValue(true)},
        }, std::nullopt},
        {"tie_default", {
            {"WestCityFWMariaInteractions", PropValue(true)},
            {"HospitalFWLyingMariaInteractions", PropValue(true)},
            {"PlaythroughKilledEnemies", PropValue(200)},
        }, std::nullopt},
        {"tie_seen_leave", {
            {"WestCityFWMariaInteractions", PropValue(true)},
            {"HospitalFWLyingMariaInteractions", PropValue(true)},
            {"PlaythroughKilledEnemies", PropValue(200)},
        }, seen_list({"Leave"})},
        {"tie_seen_both", {
            {"WestCityFWMariaInteractions", PropValue(true)},
            {"HospitalFWLyingMariaInteractions", PropValue(true)},
            {"PlaythroughKilledEnemies", PropValue(200)},
        }, seen_list({"EEnding::Leave", "Maria"})},
        {"three_way_seen_leave_maria", {
            {"WestCityFWMariaInteractions", PropValue(true)},
            {"HospitalFWLyingMariaInteractions", PropValue(true)},
            {"PlaythroughKilledEnemies", PropValue(400)},
            {"PlaythroughStompedDeadEnemies", PropValue(40)},
            {"AngelasKnifeInvestigation", PropValue(4)},
        }, seen_list({"Leave", "Maria"})},
    };

    std::cout << "{";
    for (size_t i = 0; i < cases.size(); ++i) {
        if (i) std::cout << ",";
        auto sr = sh2::calculate(cases[i].values, cases[i].seen);
        std::cout << json_escape(cases[i].id) << ":" << score_result_to_json(sr);
    }
    std::cout << "}\n";
    return 0;
}

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    SetConsoleOutputCP(CP_UTF8);
    if (argc < 2) {
        std::cerr << "Usage: test_parity.exe <save.sav | --builtin-cases>\n";
        return 2;
    }
    std::wstring arg1 = argv[1];
    if (arg1 == L"--builtin-cases") {
        return run_builtin_cases();
    }

    try {
        sh2::ParsedSave ps = sh2::load_save(arg1, sh2::get_ending_keys());
        auto vals = ps.values(sh2::get_ending_keys());
        std::optional<sh2::PropValue> seen;
        auto sit = vals.find("AlreadySeenEndings");
        if (sit != vals.end() && !sit->second.is_none()) {
            seen = sit->second;
        }
        sh2::ScoreResult sr = sh2::calculate(vals, seen);

        std::ostringstream os;
        os << "{";
        os << "\"ok\":true,";
        os << "\"size\":" << ps.size << ",";
        os << "\"container\":" << json_escape(ps.container) << ",";
        os << "\"data_len\":" << ps.data_len << ",";

        os << "\"header\":{";
        if (ps.header.valid) {
            os << "\"SaveGameVersion\":" << ps.header.save_game_version << ",";
            os << "\"PackageVersionUE4\":" << ps.header.package_version_ue4 << ",";
            if (ps.header.package_version_ue5.has_value()) {
                os << "\"PackageVersionUE5\":" << *ps.header.package_version_ue5 << ",";
            }
            os << "\"EngineVersion\":" << json_escape(ps.header.engine_version) << ",";
            os << "\"EngineChangelist\":" << ps.header.engine_changelist << ",";
            os << "\"EngineBranch\":" << json_escape(ps.header.engine_branch) << ",";
            os << "\"CustomVersionFormat\":" << ps.header.custom_version_format << ",";
            os << "\"CustomVersionsCount\":" << ps.header.custom_versions.size() << ",";
            os << "\"SaveGameClass\":" << json_escape(ps.header.save_game_class) << ",";
            os << "\"PropertiesStartOffset\":" << ps.header.properties_start_offset;
        }
        os << "},";

        os << "\"meta\":{";
        if (ps.meta.present) {
            os << "\"CompressedSize\":" << ps.meta.compressed_size << ",";
            os << "\"UncompressedSize\":" << ps.meta.uncompressed_size << ",";
            os << "\"UncompressedMatches\":" << (ps.meta.uncompressed_matches ? "true" : "false");
            if (ps.meta.save_type.has_value()) {
                os << ",\"SaveType\":" << json_escape(*ps.meta.save_type);
            }
            if (ps.meta.save_point.has_value()) {
                os << ",\"SavePoint\":" << json_escape(*ps.meta.save_point);
            }
            if (ps.meta.playtime_seconds.has_value()) {
                os << ",\"PlaytimeSeconds\":" << json_num(*ps.meta.playtime_seconds);
            }
        }
        os << "},";

        os << "\"extras\":{";
        bool ef = true;
        for (const auto& [ek, ev] : ps.extras) {
            if (!ef) os << ",";
            ef = false;
            os << json_escape(ek) << ":" << ev;
        }
        os << "},";

        os << "\"slot_notes\":[";
        for (size_t i = 0; i < ps.slot_notes.size(); ++i) {
            if (i) os << ",";
            os << json_escape(ps.slot_notes[i]);
        }
        os << "],";

        os << "\"parse_errors_count\":" << ps.parse_errors.size() << ",";
        os << "\"props_count\":" << ps.props.size() << ",";
        os << "\"hits_count\":" << ps.hits.size() << ",";
        os << "\"strings_count\":" << ps.strings.size() << ",";

        os << "\"values\":{";
        bool vf = true;
        for (const auto& [vk, vv] : vals) {
            if (!vf) os << ",";
            vf = false;
            os << json_escape(vk) << ":" << prop_value_to_json(vv);
        }
        os << "},";

        os << "\"score\":" << score_result_to_json(sr);
        os << "}\n";
        std::cout << os.str();
        return 0;
    } catch (const sh2::SaveError& e) {
        std::cout << "{\"ok\":false,\"error\":" << json_escape(e.what()) << "}\n";
        return 0;
    } catch (const std::exception& e) {
        std::cout << "{\"ok\":false,\"error\":" << json_escape(std::string("Exception: ") + e.what()) << "}\n";
        return 1;
    }
}
