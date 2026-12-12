#pragma once
// Ending scoring engine for Silent Hill 2 Remake (100% parity with scoring.py).

#include "parser.hpp"

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace sh2 {

inline constexpr const char* LEAVE = "Leave";
inline constexpr const char* MARIA = "Maria";
inline constexpr const char* WATER = "In Water";
inline constexpr const char* NOT_TRIGGERED = "Not Triggered / Default";

const std::vector<std::string>& get_endings();
const std::map<std::string, int>& get_base_points();
const std::vector<std::string>& get_info_props();
const std::vector<std::string>& get_ending_keys();

struct Factor {
    std::string prop;
    std::string name;
    std::string group;          // "counter" | "story"
    std::string description;
    std::string threshold_text;
    std::function<std::map<std::string, int>(const PropValue&)> evaluator;
    std::optional<double> target;
    std::string kind = "number"; // "number" | "bool" | "enum"
};

struct FactorResult {
    Factor factor;
    PropValue raw;              // monostate when missing
    std::string display_value;
    std::map<std::string, int> deltas;
    bool present = false;
};

struct ScoreResult {
    std::map<std::string, int> totals;
    std::vector<FactorResult> results;
    std::string winner;
    bool tie_break = false;
    std::vector<std::string> tied;
    int gap = 0;
    std::vector<std::string> ranking;
};

const std::vector<Factor>& get_factors();

std::optional<double> as_number(const PropValue& v);
bool to_bool(const PropValue& v);
std::string enum_tail(const PropValue& v);
std::string format_value(const Factor& f, const PropValue& raw);

std::optional<std::set<std::string>> seen_endings_set(const std::optional<PropValue>& seen);

struct WinnerResolution {
    std::string winner;
    bool tie_break = false;
    std::vector<std::string> tied;
};

WinnerResolution resolve_winner(
    const std::map<std::string, int>& totals,
    const std::optional<PropValue>& seen = std::nullopt);

ScoreResult calculate(
    const std::map<std::string, PropValue>& values,
    const std::optional<PropValue>& seen = std::nullopt);

} // namespace sh2
