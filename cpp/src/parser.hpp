#pragma once
// Read-only UE4/UE5 GVAS (.sav) parser with SH2 YDBx+zlib container support
// and fallback binary scanner. Zero third-party dependencies.

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace sh2 {

class SaveError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct PropValue;
using PropArray = std::vector<PropValue>;
using PropMap = std::vector<std::pair<PropValue, PropValue>>;
using PropStruct = std::vector<std::pair<std::string, PropValue>>;
using PropBytes = std::vector<uint8_t>;

struct PropValue {
    using Storage = std::variant<
        std::monostate,
        bool,
        int64_t,
        uint64_t,
        double,
        std::string,
        PropBytes,
        PropArray,
        PropMap,
        PropStruct
    >;
    Storage data;

    PropValue() : data(std::monostate{}) {}
    PropValue(std::monostate) : data(std::monostate{}) {}
    PropValue(bool b) : data(b) {}
    PropValue(int32_t i) : data(static_cast<int64_t>(i)) {}
    PropValue(int64_t i) : data(i) {}
    PropValue(uint32_t u) : data(static_cast<int64_t>(u)) {}
    PropValue(uint64_t u) : data(u) {}
    PropValue(double d) : data(d) {}
    PropValue(std::string s) : data(std::move(s)) {}
    PropValue(const char* s) : data(std::string(s)) {}
    PropValue(PropBytes b) : data(std::move(b)) {}
    PropValue(PropArray a) : data(std::move(a)) {}
    PropValue(PropMap m) : data(std::move(m)) {}
    PropValue(PropStruct st) : data(std::move(st)) {}

    bool is_none() const { return std::holds_alternative<std::monostate>(data); }
    bool is_bool() const { return std::holds_alternative<bool>(data); }
    bool is_int() const { return std::holds_alternative<int64_t>(data); }
    bool is_uint() const { return std::holds_alternative<uint64_t>(data); }
    bool is_double() const { return std::holds_alternative<double>(data); }
    bool is_string() const { return std::holds_alternative<std::string>(data); }
    bool is_bytes() const { return std::holds_alternative<PropBytes>(data); }
    bool is_array() const { return std::holds_alternative<PropArray>(data); }
    bool is_map() const { return std::holds_alternative<PropMap>(data); }
    bool is_struct() const { return std::holds_alternative<PropStruct>(data); }
};

PropValue simplify(const PropValue& v);
std::string repr_value(const PropValue& v);

struct Prop {
    std::string name;
    std::string type;
    PropValue value;
    size_t offset = 0;
    std::string path;
    std::string extra;
};

struct ScanHit {
    std::string key;
    size_t offset = 0;
    std::string encoding;
    std::string hex_context;
    std::string ascii_context;
    std::optional<Prop> decoded;
};

struct ExtractedString {
    size_t offset = 0;
    std::string encoding;
    std::string text;
};

struct GvasHeader {
    bool valid = false;
    int32_t save_game_version = 0;
    int32_t package_version_ue4 = 0;
    std::optional<int32_t> package_version_ue5;
    std::string engine_version;
    uint32_t engine_changelist = 0;
    std::string engine_branch;
    int32_t custom_version_format = 0;
    std::vector<std::pair<std::string, int32_t>> custom_versions;
    std::string save_game_class;
    size_t properties_start_offset = 0;
};

struct ContainerMeta {
    bool present = false;
    std::vector<std::string> header_strings;
    uint32_t compressed_size = 0;
    uint32_t uncompressed_size = 0;
    bool uncompressed_matches = false;
    std::optional<std::string> save_type;
    std::optional<std::string> save_point;
    std::optional<double> playtime_seconds;
};

struct ParsedSave {
    std::string path;        // UTF-8 path
    std::wstring wpath;      // Original wide path on Windows
    size_t size = 0;
    std::string container = "raw GVAS";
    GvasHeader header;
    std::vector<Prop> props;
    std::vector<std::string> parse_errors;
    std::vector<ScanHit> hits;
    std::vector<ExtractedString> strings;
    size_t data_len = 0;
    ContainerMeta meta;
    std::vector<std::string> slot_notes;
    std::map<std::string, uint32_t> extras;

    const Prop* lookup(const std::string& key) const;
    std::map<std::string, PropValue> values(const std::vector<std::string>& keys) const;
};

struct SlotMapping {
    int slot;
    const char* name;
    const char* confidence;
};

constexpr int ENDING_SLOT_COUNT = 21;
const std::vector<SlotMapping>& get_slot_map();
bool name_matches(const std::string& actual, const std::string& key);

// UTF-8 <-> UTF-16 helpers for Windows paths
std::string wide_to_utf8(const std::wstring& w);
std::wstring utf8_to_wide(const std::string& s);

// Strictly read-only file loader (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE).
std::vector<uint8_t> read_file_readonly(const std::wstring& wpath);

// Public save parser API matching parser.load_save(path, keys)
ParsedSave load_save(const std::wstring& wpath, const std::vector<std::string>& keys);
ParsedSave load_save_utf8(const std::string& utf8_path, const std::vector<std::string>& keys);

// Exposed for unit/parity testing
std::map<std::string, uint32_t> read_uca_endings(const std::wstring& wpath);
std::map<std::string, uint32_t> read_persistent_endings(const std::wstring& wpath);

} // namespace sh2
