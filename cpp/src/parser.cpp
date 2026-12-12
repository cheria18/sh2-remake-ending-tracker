#include "parser.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace sh2 {

// ============================================================================
// UTF-8 / UTF-16 conversion & strictly read-only Win32 file reader
// ============================================================================

std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

namespace {

struct ScopedHandle {
    HANDLE h = INVALID_HANDLE_VALUE;
    ~ScopedHandle() {
        if (h != INVALID_HANDLE_VALUE && h != nullptr) {
            CloseHandle(h);
        }
    }
};

std::wstring get_parent_dir(const std::wstring& p) {
    size_t pos = p.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return L".";
    return p.substr(0, pos);
}

std::wstring join_path(const std::wstring& dir, const wchar_t* leaf) {
    if (dir.empty()) return leaf;
    wchar_t back = dir.back();
    if (back == L'\\' || back == L'/') return dir + leaf;
    return dir + L"\\" + leaf;
}

bool try_read_file_readonly_silent(const std::wstring& wpath, std::vector<uint8_t>& out) {
    out.clear();
    DWORD attrs = GetFileAttributesW(wpath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        return false;
    }
    ScopedHandle fh{CreateFileW(
        wpath.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr)};
    if (fh.h == INVALID_HANDLE_VALUE) {
        return false;
    }
    LARGE_INTEGER li{};
    if (!GetFileSizeEx(fh.h, &li) || li.QuadPart < 0 || li.QuadPart > (256LL << 20)) {
        return false;
    }
    size_t sz = static_cast<size_t>(li.QuadPart);
    out.resize(sz);
    size_t total = 0;
    while (total < sz) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(sz - total, 1u << 20));
        DWORD got = 0;
        if (!ReadFile(fh.h, out.data() + total, chunk, &got, nullptr)) {
            return false;
        }
        if (got == 0) break;
        total += got;
    }
    out.resize(total);
    return true;
}

} // namespace

std::vector<uint8_t> read_file_readonly(const std::wstring& wpath) {
    std::string u8 = wide_to_utf8(wpath);
    if (wpath.empty()) {
        throw SaveError("File not found:\n" + u8);
    }
    DWORD attrs = GetFileAttributesW(wpath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        throw SaveError("File not found:\n" + u8);
    }
    ScopedHandle fh{CreateFileW(
        wpath.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr)};
    if (fh.h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (err == ERROR_ACCESS_DENIED || err == ERROR_SHARING_VIOLATION || err == ERROR_LOCK_VIOLATION) {
            throw SaveError("The file is locked or access was denied. The game may be writing it; try again in a moment.");
        }
        throw SaveError("Could not read the file (Win32 error " + std::to_string(err) + ").");
    }
    LARGE_INTEGER li{};
    if (!GetFileSizeEx(fh.h, &li) || li.QuadPart < 0) {
        throw SaveError("Could not query file size.");
    }
    if (li.QuadPart > (256LL << 20)) {
        throw SaveError("File is too large to be a valid GVAS save (> 256 MB).");
    }
    size_t sz = static_cast<size_t>(li.QuadPart);
    std::vector<uint8_t> out(sz);
    size_t total = 0;
    while (total < sz) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(sz - total, 1u << 20));
        DWORD got = 0;
        if (!ReadFile(fh.h, out.data() + total, chunk, &got, nullptr)) {
            throw SaveError("Error while reading file bytes.");
        }
        if (got == 0) break;
        total += got;
    }
    out.resize(total);
    return out;
}

// ============================================================================
// Self-contained RFC 1951 DEFLATE + RFC 1950 zlib + RFC 1952 gzip decompressor
// ============================================================================

namespace {

constexpr size_t MAX_DECOMPRESSED_BYTES = 128u << 20; // 128 MB safety cap

struct BitStream {
    const uint8_t* data = nullptr;
    size_t len = 0;
    size_t byte_pos = 0;
    uint64_t bit_buf = 0;
    int bit_cnt = 0;

    void fill(int need) {
        while (bit_cnt < need && byte_pos < len) {
            bit_buf |= static_cast<uint64_t>(data[byte_pos++]) << bit_cnt;
            bit_cnt += 8;
        }
    }

    bool get_bits(int n, uint32_t& out) {
        if (n == 0) {
            out = 0;
            return true;
        }
        fill(n);
        if (bit_cnt < n) return false;
        out = static_cast<uint32_t>(bit_buf & ((1ULL << n) - 1ULL));
        bit_buf >>= n;
        bit_cnt -= n;
        return true;
    }

    void align_byte() {
        int drop = bit_cnt & 7;
        bit_buf >>= drop;
        bit_cnt -= drop;
    }

    bool read_raw_bytes(uint8_t* dst, size_t n) {
        align_byte();
        while (n > 0 && bit_cnt >= 8) {
            *dst++ = static_cast<uint8_t>(bit_buf & 0xFF);
            bit_buf >>= 8;
            bit_cnt -= 8;
            --n;
        }
        if (byte_pos + n > len) return false;
        if (n > 0) {
            std::memcpy(dst, data + byte_pos, n);
            byte_pos += n;
        }
        return true;
    }

    size_t consumed_bytes() const {
        return byte_pos - static_cast<size_t>(bit_cnt / 8);
    }
};

struct HuffTable {
    static constexpr int MAX_BITS = 15;
    std::array<int, MAX_BITS + 1> count{};
    std::array<int, MAX_BITS + 1> first_code{};
    std::array<int, MAX_BITS + 1> first_sym{};
    std::array<uint16_t, 320> symbols{};
    int max_len = 0;

    bool build(const uint8_t* lengths, int num_syms) {
        count.fill(0);
        max_len = 0;
        for (int i = 0; i < num_syms; ++i) {
            int l = lengths[i];
            if (l > MAX_BITS) return false;
            if (l > 0) {
                count[l]++;
                if (l > max_len) max_len = l;
            }
        }
        if (max_len == 0) {
            // Empty tree (valid e.g. for unused distance table if only literals exist)
            return true;
        }
        int code = 0;
        int sym_idx = 0;
        for (int bits = 1; bits <= MAX_BITS; ++bits) {
            code <<= 1;
            if (code + count[bits] > (1 << bits)) {
                return false; // oversubscribed Huffman tree
            }
            first_code[bits] = code;
            first_sym[bits] = sym_idx;
            code += count[bits];
            sym_idx += count[bits];
        }
        std::array<int, MAX_BITS + 1> next_pos = first_sym;
        for (int i = 0; i < num_syms; ++i) {
            int l = lengths[i];
            if (l > 0) {
                symbols[next_pos[l]++] = static_cast<uint16_t>(i);
            }
        }
        return true;
    }

    bool decode(BitStream& bs, int& out_sym) const {
        if (max_len == 0) return false;
        bs.fill(max_len);
        int code = 0;
        for (int bits = 1; bits <= max_len; ++bits) {
            if (bs.bit_cnt < 1) {
                bs.fill(1);
                if (bs.bit_cnt < 1) return false;
            }
            code = (code << 1) | static_cast<int>(bs.bit_buf & 1ULL);
            bs.bit_buf >>= 1;
            bs.bit_cnt -= 1;
            int fc = first_code[bits];
            int c = count[bits];
            if (code >= fc && code - fc < c) {
                out_sym = symbols[first_sym[bits] + (code - fc)];
                return true;
            }
        }
        return false;
    }
};

uint32_t compute_adler32(const uint8_t* data, size_t len) {
    constexpr uint32_t MOD_ADLER = 65521;
    uint32_t s1 = 1;
    uint32_t s2 = 0;
    size_t i = 0;
    while (i < len) {
        size_t block = std::min<size_t>(len - i, 5552);
        for (size_t j = 0; j < block; ++j) {
            s1 += data[i + j];
            s2 += s1;
        }
        s1 %= MOD_ADLER;
        s2 %= MOD_ADLER;
        i += block;
    }
    return (s2 << 16) | s1;
}

bool inflate_raw(const uint8_t* src, size_t src_len, std::vector<uint8_t>& out, size_t& bytes_used, size_t hint_usize = 0) {
    out.clear();
    if (hint_usize > 0 && hint_usize <= (64u << 20)) {
        out.reserve(hint_usize);
    }
    BitStream bs{src, src_len, 0, 0, 0};

    static constexpr int LEN_BASE[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,
        35,43,51,59,67,83,99,115,131,163,195,227,258};
    static constexpr int LEN_EXTRA[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,
        3,3,3,3,4,4,4,4,5,5,5,5,0};
    static constexpr int DIST_BASE[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,
        257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    static constexpr int DIST_EXTRA[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,
        7,7,8,8,9,9,10,10,11,11,12,12,13,13};
    static constexpr int CL_ORDER[19] = {
        16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};

    bool bfinal = false;
    while (!bfinal) {
        uint32_t hdr = 0;
        if (!bs.get_bits(3, hdr)) return false;
        bfinal = (hdr & 1u) != 0;
        uint32_t btype = (hdr >> 1) & 3u;

        if (btype == 0) {
            uint8_t lh[4];
            if (!bs.read_raw_bytes(lh, 4)) return false;
            uint16_t blen = static_cast<uint16_t>(lh[0] | (lh[1] << 8));
            uint16_t nlen = static_cast<uint16_t>(lh[2] | (lh[3] << 8));
            if (static_cast<uint16_t>(blen ^ 0xFFFFu) != nlen) return false;
            if (out.size() + blen > MAX_DECOMPRESSED_BYTES) return false;
            size_t old_sz = out.size();
            out.resize(old_sz + blen);
            if (!bs.read_raw_bytes(out.data() + old_sz, blen)) return false;
        } else if (btype == 1 || btype == 2) {
            HuffTable lit_tab, dist_tab;
            if (btype == 1) {
                uint8_t ll[288], dl[32];
                for (int i = 0; i <= 143; ++i) ll[i] = 8;
                for (int i = 144; i <= 255; ++i) ll[i] = 9;
                for (int i = 256; i <= 279; ++i) ll[i] = 7;
                for (int i = 280; i <= 287; ++i) ll[i] = 8;
                for (int i = 0; i < 32; ++i) dl[i] = 5;
                if (!lit_tab.build(ll, 288) || !dist_tab.build(dl, 32)) return false;
            } else {
                uint32_t hlit_v = 0, hdist_v = 0, hclen_v = 0;
                if (!bs.get_bits(5, hlit_v) || !bs.get_bits(5, hdist_v) || !bs.get_bits(4, hclen_v)) return false;
                int hlit = static_cast<int>(hlit_v) + 257;
                int hdist = static_cast<int>(hdist_v) + 1;
                int hclen = static_cast<int>(hclen_v) + 4;
                if (hlit > 286 || hdist > 30) return false;

                uint8_t cl_lens[19]{};
                for (int i = 0; i < hclen; ++i) {
                    uint32_t v = 0;
                    if (!bs.get_bits(3, v)) return false;
                    cl_lens[CL_ORDER[i]] = static_cast<uint8_t>(v);
                }
                HuffTable cl_tab;
                if (!cl_tab.build(cl_lens, 19)) return false;

                uint8_t lengths[320]{};
                int total_syms = hlit + hdist;
                int idx = 0;
                while (idx < total_syms) {
                    int sym = 0;
                    if (!cl_tab.decode(bs, sym)) return false;
                    if (sym < 16) {
                        lengths[idx++] = static_cast<uint8_t>(sym);
                    } else if (sym == 16) {
                        if (idx == 0) return false;
                        uint32_t rep = 0;
                        if (!bs.get_bits(2, rep)) return false;
                        int cnt = static_cast<int>(rep) + 3;
                        if (idx + cnt > total_syms) return false;
                        uint8_t prev = lengths[idx - 1];
                        for (int k = 0; k < cnt; ++k) lengths[idx++] = prev;
                    } else if (sym == 17) {
                        uint32_t rep = 0;
                        if (!bs.get_bits(3, rep)) return false;
                        int cnt = static_cast<int>(rep) + 3;
                        if (idx + cnt > total_syms) return false;
                        for (int k = 0; k < cnt; ++k) lengths[idx++] = 0;
                    } else if (sym == 18) {
                        uint32_t rep = 0;
                        if (!bs.get_bits(7, rep)) return false;
                        int cnt = static_cast<int>(rep) + 11;
                        if (idx + cnt > total_syms) return false;
                        for (int k = 0; k < cnt; ++k) lengths[idx++] = 0;
                    } else {
                        return false;
                    }
                }
                if (lengths[256] == 0) return false; // End-of-block symbol must be present
                if (!lit_tab.build(lengths, hlit) || !dist_tab.build(lengths + hlit, hdist)) return false;
            }

            while (true) {
                int sym = 0;
                if (!lit_tab.decode(bs, sym)) return false;
                if (sym < 256) {
                    if (out.size() + 1 > MAX_DECOMPRESSED_BYTES) return false;
                    out.push_back(static_cast<uint8_t>(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    int lidx = sym - 257;
                    if (lidx < 0 || lidx >= 29) return false;
                    uint32_t lextra = 0;
                    if (!bs.get_bits(LEN_EXTRA[lidx], lextra)) return false;
                    size_t match_len = static_cast<size_t>(LEN_BASE[lidx] + lextra);

                    int dsym = 0;
                    if (!dist_tab.decode(bs, dsym) || dsym < 0 || dsym >= 30) return false;
                    uint32_t dextra = 0;
                    if (!bs.get_bits(DIST_EXTRA[dsym], dextra)) return false;
                    size_t match_dist = static_cast<size_t>(DIST_BASE[dsym] + dextra);

                    if (match_dist == 0 || match_dist > out.size()) return false;
                    if (out.size() + match_len > MAX_DECOMPRESSED_BYTES) return false;

                    size_t start_pos = out.size() - match_dist;
                    if (match_dist >= match_len) {
                        size_t cur = out.size();
                        out.resize(cur + match_len);
                        std::memcpy(out.data() + cur, out.data() + start_pos, match_len);
                    } else {
                        for (size_t k = 0; k < match_len; ++k) {
                            out.push_back(out[start_pos + k]);
                        }
                    }
                }
            }
        } else {
            return false;
        }
    }
    bs.align_byte();
    bytes_used = bs.consumed_bytes();
    return true;
}

bool decompress_zlib(const uint8_t* src, size_t src_len, std::vector<uint8_t>& out, bool strict_trailer, size_t hint_usize = 0) {
    if (src_len < 2) return false;
    uint8_t cmf = src[0];
    uint8_t flg = src[1];
    if ((cmf & 0x0Fu) != 8u) return false;
    if ((cmf >> 4) > 7u) return false;
    if ((((static_cast<uint32_t>(cmf) << 8) | flg) % 31u) != 0u) return false;
    if ((flg & 0x20u) != 0u) return false; // FDICT not used in GVAS

    size_t used = 0;
    if (!inflate_raw(src + 2, src_len - 2, out, used, hint_usize)) return false;
    if (strict_trailer) {
        if (2 + used + 4 > src_len) return false;
        const uint8_t* ad = src + 2 + used;
        uint32_t expected = (static_cast<uint32_t>(ad[0]) << 24) |
                            (static_cast<uint32_t>(ad[1]) << 16) |
                            (static_cast<uint32_t>(ad[2]) << 8) |
                            static_cast<uint32_t>(ad[3]);
        if (compute_adler32(out.data(), out.size()) != expected) return false;
    } else if (2 + used + 4 <= src_len) {
        const uint8_t* ad = src + 2 + used;
        uint32_t expected = (static_cast<uint32_t>(ad[0]) << 24) |
                            (static_cast<uint32_t>(ad[1]) << 16) |
                            (static_cast<uint32_t>(ad[2]) << 8) |
                            static_cast<uint32_t>(ad[3]);
        if (compute_adler32(out.data(), out.size()) != expected) return false;
    }
    return true;
}

bool decompress_gzip(const uint8_t* src, size_t src_len, std::vector<uint8_t>& out) {
    if (src_len < 10) return false;
    if (src[0] != 0x1F || src[1] != 0x8B || src[2] != 0x08) return false;
    uint8_t flg = src[3];
    size_t pos = 10;
    if (flg & 0x04) { // FEXTRA
        if (pos + 2 > src_len) return false;
        uint16_t xlen = static_cast<uint16_t>(src[pos] | (src[pos + 1] << 8));
        pos += 2 + xlen;
    }
    if (flg & 0x08) { // FNAME
        while (pos < src_len && src[pos] != 0) ++pos;
        ++pos;
    }
    if (flg & 0x10) { // FCOMMENT
        while (pos < src_len && src[pos] != 0) ++pos;
        ++pos;
    }
    if (flg & 0x02) { // FHCRC
        pos += 2;
    }
    if (pos >= src_len) return false;
    size_t used = 0;
    return inflate_raw(src + pos, src_len - pos, out, used);
}

bool decompress_by_wbits(int wbits, const uint8_t* src, size_t src_len, std::vector<uint8_t>& out) {
    if (wbits == 15) return decompress_zlib(src, src_len, out, false);
    if (wbits == 31) return decompress_gzip(src, src_len, out);
    if (wbits == -15) {
        size_t used = 0;
        return inflate_raw(src, src_len, out, used);
    }
    return false;
}

// ============================================================================
// Little-endian binary reader & helpers
// ============================================================================

uint16_t read_u16_le(const uint8_t* p) {
    uint16_t v;
    std::memcpy(&v, p, 2);
    return v;
}

int16_t read_i16_le(const uint8_t* p) {
    int16_t v;
    std::memcpy(&v, p, 2);
    return v;
}

uint32_t read_u32_le(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

int32_t read_i32_le(const uint8_t* p) {
    int32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

uint64_t read_u64_le(const uint8_t* p) {
    uint64_t v;
    std::memcpy(&v, p, 8);
    return v;
}

int64_t read_i64_le(const uint8_t* p) {
    int64_t v;
    std::memcpy(&v, p, 8);
    return v;
}

float read_f32_le(const uint8_t* p) {
    float v;
    std::memcpy(&v, p, 4);
    return v;
}

double read_f64_le(const uint8_t* p) {
    double v;
    std::memcpy(&v, p, 8);
    return v;
}

std::string hex_upper(const uint8_t* p, size_t n) {
    static constexpr char HEX[] = "0123456789ABCDEF";
    std::string s;
    s.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        s.push_back(HEX[p[i] >> 4]);
        s.push_back(HEX[p[i] & 0x0F]);
    }
    return s;
}

std::string fmt_hex_offset(size_t off) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "0x%zX", off);
    return buf;
}

void append_utf8_codepoint(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

std::string decode_utf16le_replace(const uint8_t* b, size_t byte_len) {
    std::string out;
    size_t units = byte_len / 2;
    out.reserve(units);
    for (size_t i = 0; i < units; ++i) {
        uint16_t u = read_u16_le(b + i * 2);
        if (u >= 0xD800 && u <= 0xDBFF) {
            if (i + 1 < units) {
                uint16_t u2 = read_u16_le(b + (i + 1) * 2);
                if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
                    uint32_t cp = 0x10000u + ((static_cast<uint32_t>(u - 0xD800u) << 10) | (u2 - 0xDC00u));
                    append_utf8_codepoint(out, cp);
                    ++i;
                    continue;
                }
            }
            append_utf8_codepoint(out, 0xFFFDu);
        } else if (u >= 0xDC00 && u <= 0xDFFF) {
            append_utf8_codepoint(out, 0xFFFDu);
        } else {
            append_utf8_codepoint(out, u);
        }
    }
    if (byte_len & 1) {
        append_utf8_codepoint(out, 0xFFFDu);
    }
    while (!out.empty() && out.back() == '\0') {
        out.pop_back();
    }
    return out;
}

std::string decode_utf8_replace(const uint8_t* b, size_t len) {
    // Validate UTF-8 and replace ill-formed sequences with U+FFFD
    std::string out;
    out.reserve(len);
    size_t i = 0;
    while (i < len) {
        uint8_t c = b[i];
        if (c < 0x80) {
            out.push_back(static_cast<char>(c));
            ++i;
        } else if ((c >> 5) == 0x6 && i + 1 < len && (b[i + 1] & 0xC0) == 0x80) {
            uint32_t cp = ((c & 0x1Fu) << 6) | (b[i + 1] & 0x3Fu);
            if (cp >= 0x80) {
                out.append(reinterpret_cast<const char*>(b + i), 2);
                i += 2;
            } else {
                append_utf8_codepoint(out, 0xFFFDu);
                ++i;
            }
        } else if ((c >> 4) == 0xE && i + 2 < len && (b[i + 1] & 0xC0) == 0x80 && (b[i + 2] & 0xC0) == 0x80) {
            uint32_t cp = ((c & 0x0Fu) << 12) | ((b[i + 1] & 0x3Fu) << 6) | (b[i + 2] & 0x3Fu);
            if (cp >= 0x800 && !(cp >= 0xD800 && cp <= 0xDFFF)) {
                out.append(reinterpret_cast<const char*>(b + i), 3);
                i += 3;
            } else {
                append_utf8_codepoint(out, 0xFFFDu);
                ++i;
            }
        } else if ((c >> 3) == 0x1E && i + 3 < len && (b[i + 1] & 0xC0) == 0x80 &&
                   (b[i + 2] & 0xC0) == 0x80 && (b[i + 3] & 0xC0) == 0x80) {
            uint32_t cp = ((c & 0x07u) << 18) | ((b[i + 1] & 0x3Fu) << 12) |
                          ((b[i + 2] & 0x3Fu) << 6) | (b[i + 3] & 0x3Fu);
            if (cp >= 0x10000 && cp <= 0x10FFFF) {
                out.append(reinterpret_cast<const char*>(b + i), 4);
                i += 4;
            } else {
                append_utf8_codepoint(out, 0xFFFDu);
                ++i;
            }
        } else {
            append_utf8_codepoint(out, 0xFFFDu);
            ++i;
        }
    }
    while (!out.empty() && out.back() == '\0') {
        out.pop_back();
    }
    return out;
}

class Reader {
public:
    const uint8_t* d = nullptr;
    size_t len = 0;
    size_t p = 0;

    Reader(const uint8_t* data, size_t size, size_t pos = 0) : d(data), len(size), p(pos) {}

    void need(int64_t n) const {
        if (n < 0 || static_cast<uint64_t>(p) + static_cast<uint64_t>(n) > len) {
            throw SaveError("Unexpected end of data at " + fmt_hex_offset(p));
        }
    }

    const uint8_t* raw_ptr(int64_t n) {
        need(n);
        const uint8_t* ptr = d + p;
        p += static_cast<size_t>(n);
        return ptr;
    }

    PropBytes raw_vec(int64_t n) {
        const uint8_t* ptr = raw_ptr(n);
        return PropBytes(ptr, ptr + n);
    }

    uint8_t u8() { return raw_ptr(1)[0]; }
    int8_t i8() { return static_cast<int8_t>(raw_ptr(1)[0]); }
    int16_t i16() { return read_i16_le(raw_ptr(2)); }
    uint16_t u16() { return read_u16_le(raw_ptr(2)); }
    int32_t i32() { return read_i32_le(raw_ptr(4)); }
    uint32_t u32() { return read_u32_le(raw_ptr(4)); }
    int64_t i64() { return read_i64_le(raw_ptr(8)); }
    uint64_t u64() { return read_u64_le(raw_ptr(8)); }
    double f32() { return static_cast<double>(read_f32_le(raw_ptr(4))); }
    double f64() { return read_f64_le(raw_ptr(8)); }

    std::string guid() {
        const uint8_t* ptr = raw_ptr(16);
        return hex_upper(ptr, 16);
    }

    std::string fstring() {
        int32_t n = i32();
        if (n == 0) return "";
        int64_t abs_n = std::abs(static_cast<int64_t>(n));
        if (abs_n > 1'000'000) {
            throw SaveError("Implausible string length " + std::to_string(n) + " at " + fmt_hex_offset(p - 4));
        }
        if (n < 0) {
            int64_t blen = (-static_cast<int64_t>(n)) * 2;
            const uint8_t* ptr = raw_ptr(blen);
            return decode_utf16le_replace(ptr, static_cast<size_t>(blen));
        }
        const uint8_t* ptr = raw_ptr(n);
        return decode_utf8_replace(ptr, static_cast<size_t>(n));
    }
};

ptrdiff_t find_bytes(const uint8_t* hay, size_t hay_len, const uint8_t* needle, size_t needle_len, size_t start = 0, size_t end_limit = SIZE_MAX) {
    size_t lim = std::min(hay_len, end_limit);
    if (needle_len == 0) return start <= lim ? static_cast<ptrdiff_t>(start) : -1;
    if (start + needle_len > lim) return -1;
    const uint8_t* first = hay + start;
    const uint8_t* last = hay + lim;
    const uint8_t* res = std::search(first, last, needle, needle + needle_len);
    if (res == last) return -1;
    return static_cast<ptrdiff_t>(res - hay);
}

ptrdiff_t rfind_bytes(const uint8_t* hay, size_t start, size_t end_limit, const uint8_t* needle, size_t needle_len) {
    if (needle_len == 0 || start + needle_len > end_limit) return -1;
    const uint8_t* res = std::find_end(hay + start, hay + end_limit, needle, needle + needle_len);
    if (res == hay + end_limit) return -1;
    return static_cast<ptrdiff_t>(res - hay);
}

// Half-to-even rounding to 2 decimals matching Python round(x, 2)
double round_2_even(double x) {
    return std::nearbyint(x * 100.0) / 100.0;
}

std::optional<std::pair<std::vector<uint8_t>, ContainerMeta>> parse_sh2_container(const uint8_t* data, size_t len) {
    ptrdiff_t i = find_bytes(data, len, reinterpret_cast<const uint8_t*>("YDBx"), 4, 0, 1024);
    if (i < 0 || static_cast<size_t>(i) + 12 > len) {
        return std::nullopt;
    }
    size_t idx = static_cast<size_t>(i);
    uint32_t csize = read_u32_le(data + idx + 4);
    uint32_t usize = read_u32_le(data + idx + 8);

    std::vector<uint8_t> out;
    bool ok = false;
    if (csize > 0 && idx + 12 + csize <= len) {
        ok = decompress_zlib(data + idx + 12, csize, out, true, usize);
    } else if (csize == 0) {
        ok = decompress_zlib(data + idx + 12, len - (idx + 12), out, true, usize);
    }
    if (!ok) {
        ok = decompress_zlib(data + idx + 12, len - (idx + 12), out, false, usize);
    }
    if (!ok || out.size() < 4 || std::memcmp(out.data(), "GVAS", 4) != 0) {
        return std::nullopt;
    }

    ContainerMeta meta;
    meta.present = true;
    meta.compressed_size = csize;
    meta.uncompressed_size = usize;
    meta.uncompressed_matches = (out.size() == usize);

    size_t pos = 0;
    while (pos < idx) {
        if (data[pos] >= 0x20 && data[pos] <= 0x7E) {
            size_t s = pos;
            while (pos < idx && data[pos] >= 0x20 && data[pos] <= 0x7E) ++pos;
            if (pos - s >= 4) {
                meta.header_strings.emplace_back(reinterpret_cast<const char*>(data + s), pos - s);
            }
        } else {
            ++pos;
        }
    }

    if (meta.header_strings.size() >= 2) {
        std::string stype = meta.header_strings[meta.header_strings.size() - 2];
        for (const auto& s : meta.header_strings) {
            if (s == "SavePoint" || s == "Autosave") {
                stype = s;
                break;
            }
        }
        meta.save_type = stype;
        meta.save_point = meta.header_strings.back();
    }

    const uint8_t marker_bytes[4] = {0x01, 0x00, 0xAD, 0xDE};
    ptrdiff_t marker = rfind_bytes(data, 0, idx, marker_bytes, 4);
    if (marker >= 0 && static_cast<size_t>(marker) + 12 <= idx) {
        int64_t ticks = read_i64_le(data + marker + 4);
        if (ticks >= 0 && ticks < 100'000'000'000'000LL) {
            meta.playtime_seconds = round_2_even(static_cast<double>(ticks) / 1e7);
        }
    }
    return std::make_pair(std::move(out), std::move(meta));
}

std::pair<std::optional<std::vector<uint8_t>>, std::string> decompress_container(const uint8_t* data, size_t len) {
    if (len >= 4 && std::memcmp(data, "GVAS", 4) == 0) {
        return {std::vector<uint8_t>(data, data + len), "raw GVAS"};
    }
    if (auto sh2 = parse_sh2_container(data, len)) {
        return {std::move(sh2->first), "SH2 slot container (YDBx + zlib)"};
    }
    ptrdiff_t idx = find_bytes(data, len, reinterpret_cast<const uint8_t*>("GVAS"), 4, 0, 256);
    if (idx > 0) {
        return {std::vector<uint8_t>(data + idx, data + len),
                "GVAS at offset " + fmt_hex_offset(static_cast<size_t>(idx)) + " (wrapped)"};
    }
    static constexpr std::pair<int, const char*> FORMATS[] = {
        {15, "zlib"}, {31, "gzip"}, {-15, "raw deflate"}};
    static constexpr size_t OFFSETS[] = {0, 4, 8, 12, 16, 20, 24, 32};

    for (auto [wbits, label] : FORMATS) {
        for (size_t off : OFFSETS) {
            if (off >= len) continue;
            std::vector<uint8_t> out;
            if (!decompress_by_wbits(wbits, data + off, len - off, out)) continue;
            if (out.size() >= 4 && std::memcmp(out.data(), "GVAS", 4) == 0) {
                return {std::move(out), std::string(label) + "-compressed (offset " + std::to_string(off) + ")"};
            }
            ptrdiff_t gi = find_bytes(out.data(), out.size(), reinterpret_cast<const uint8_t*>("GVAS"), 4, 0, 256);
            if (gi >= 0) {
                std::vector<uint8_t> sliced(out.begin() + gi, out.end());
                return {std::move(sliced),
                        std::string(label) + "-compressed (offset " + std::to_string(off) + "), GVAS at +" + std::to_string(gi)};
            }
        }
    }
    return {std::nullopt, "unknown (possibly Oodle-compressed or not a GVAS file)"};
}

// ============================================================================
// GVAS property parser
// ============================================================================

class GvasParser {
public:
    Reader r;
    GvasHeader header;
    std::vector<Prop> props;
    std::vector<std::string> errors;

    GvasParser(const uint8_t* data, size_t len) : r(data, len, 0) {}

    void parse_header() {
        const uint8_t* magic = r.raw_ptr(4);
        if (std::memcmp(magic, "GVAS", 4) != 0) {
            throw SaveError("Missing GVAS magic");
        }
        header.save_game_version = r.i32();
        header.package_version_ue4 = r.i32();
        if (header.save_game_version >= 3) {
            header.package_version_ue5 = r.i32();
        }
        uint16_t maj = r.u16();
        uint16_t minv = r.u16();
        uint16_t pat = r.u16();
        header.engine_version = std::to_string(maj) + "." + std::to_string(minv) + "." + std::to_string(pat);
        header.engine_changelist = r.u32();
        header.engine_branch = r.fstring();
        header.custom_version_format = r.i32();
        int32_t n = r.i32();
        if (n < 0 || n >= 10000) {
            throw SaveError("Bad custom version count");
        }
        header.custom_versions.reserve(static_cast<size_t>(n));
        for (int32_t i = 0; i < n; ++i) {
            std::string g = r.guid();
            int32_t v = r.i32();
            header.custom_versions.emplace_back(std::move(g), v);
        }
        header.save_game_class = r.fstring();
        header.properties_start_offset = r.p;
        header.valid = true;
    }

    GvasParser& parse() {
        parse_header();
        try {
            read_properties(r, "", 0);
        } catch (const SaveError& e) {
            errors.emplace_back(e.what());
        } catch (const std::exception& e) {
            errors.emplace_back(std::string("Exception: ") + e.what());
        }
        return *this;
    }

    PropStruct read_properties(Reader& rd, const std::string& path, int depth = 0) {
        if (depth > 64) {
            throw SaveError("Maximum property nesting depth exceeded");
        }
        PropStruct result;
        while (rd.p < rd.len) {
            size_t start = rd.p;
            std::string name = rd.fstring();
            if (name == "None" || name.empty()) {
                break;
            }
            std::string ptype = rd.fstring();
            int64_t size = rd.i64();
            if (size < 0 || static_cast<uint64_t>(size) > rd.len) {
                throw SaveError("Bad property size " + std::to_string(size) + " for '" + name + "' at " + fmt_hex_offset(start));
            }
            Prop prop = read_property_body(rd, name, ptype, size, start, path, depth);
            auto it = std::find_if(result.begin(), result.end(), [&](const auto& kv) { return kv.first == name; });
            if (it != result.end()) {
                it->second = prop.value;
            } else {
                result.emplace_back(name, prop.value);
            }
        }
        return result;
    }

    Prop read_property_body(Reader& rd, const std::string& name, const std::string& ptype, int64_t size, size_t start, const std::string& path, int depth = 0) {
        std::string full = path.empty() ? name : (path + "/" + name);
        std::string extra;
        PropValue v;
        std::optional<size_t> end_pos;
        try {
            if (ptype == "BoolProperty") {
                bool bv = rd.u8() != 0;
                rd.u8();
                v = PropValue(bv);
                end_pos = rd.p;
            } else {
                if (ptype == "StructProperty") {
                    extra = rd.fstring();
                    rd.guid();
                } else if (ptype == "ByteProperty" || ptype == "EnumProperty" ||
                           ptype == "ArrayProperty" || ptype == "SetProperty") {
                    extra = rd.fstring();
                } else if (ptype == "MapProperty") {
                    std::string kt = rd.fstring();
                    std::string vt = rd.fstring();
                    extra = kt + "," + vt;
                }
                rd.u8(); // has-guid flag
                size_t body = rd.p;
                if (static_cast<uint64_t>(body) + static_cast<uint64_t>(size) > rd.len) {
                    throw SaveError("Property '" + name + "' overruns file");
                }
                size_t declared_end = body + static_cast<size_t>(size);
                end_pos = declared_end;
                v = read_value(rd, ptype, extra, size, declared_end, full, depth);
            }
        } catch (const std::exception& e) {
            errors.push_back(full + " (" + ptype + ") @" + fmt_hex_offset(start) + ": " + e.what());
            v = PropValue{};
            end_pos = std::nullopt;
        }
        Prop prop{name, ptype, std::move(v), start, path, extra};
        props.push_back(prop);
        if (end_pos.has_value() && ptype != "BoolProperty") {
            rd.p = *end_pos;
        } else if (!end_pos.has_value()) {
            throw SaveError("Could not recover after '" + name + "'");
        }
        return prop;
    }

private:
    static bool read_simple_struct(Reader& rd, const std::string& stype, PropValue& out) {
        auto pack_doubles = [&](int cnt) {
            PropArray arr;
            arr.reserve(static_cast<size_t>(cnt));
            for (int i = 0; i < cnt; ++i) arr.emplace_back(rd.f64());
            out = PropValue(std::move(arr));
            return true;
        };
        auto pack_floats = [&](int cnt) {
            PropArray arr;
            arr.reserve(static_cast<size_t>(cnt));
            for (int i = 0; i < cnt; ++i) arr.emplace_back(rd.f32());
            out = PropValue(std::move(arr));
            return true;
        };
        if (stype == "Vector" || stype == "Rotator") return pack_doubles(3);
        if (stype == "Quat") return pack_doubles(4);
        if (stype == "Vector2D") return pack_doubles(2);
        if (stype == "Vector3f") return pack_floats(3);
        if (stype == "LinearColor") return pack_floats(4);
        if (stype == "Color") {
            PropArray arr;
            arr.reserve(4);
            for (int i = 0; i < 4; ++i) arr.emplace_back(static_cast<int64_t>(rd.u8()));
            out = PropValue(std::move(arr));
            return true;
        }
        if (stype == "DateTime" || stype == "Timespan") {
            PropArray arr;
            arr.emplace_back(rd.i64());
            out = PropValue(std::move(arr));
            return true;
        }
        if (stype == "IntPoint") {
            PropArray arr;
            arr.emplace_back(static_cast<int64_t>(rd.i32()));
            arr.emplace_back(static_cast<int64_t>(rd.i32()));
            out = PropValue(std::move(arr));
            return true;
        }
        return false;
    }

    PropValue read_struct(Reader& rd, const std::string& stype, const std::string& full, int depth) {
        PropValue simple;
        if (read_simple_struct(rd, stype, simple)) {
            return simple;
        }
        if (stype == "Guid") {
            return PropValue(rd.guid());
        }
        return PropValue(read_properties(rd, full, depth + 1));
    }

    PropValue read_element(Reader& rd, const std::string& etype, const std::string& full, const std::string& struct_type, int depth) {
        if (etype == "BoolProperty") return PropValue(rd.u8() != 0);
        if (etype == "IntProperty") return PropValue(static_cast<int64_t>(rd.i32()));
        if (etype == "UInt32Property") return PropValue(static_cast<int64_t>(rd.u32()));
        if (etype == "Int64Property") return PropValue(rd.i64());
        if (etype == "FloatProperty") return PropValue(rd.f32());
        if (etype == "DoubleProperty") return PropValue(rd.f64());
        if (etype == "StrProperty" || etype == "NameProperty" || etype == "EnumProperty" ||
            etype == "ObjectProperty" || etype == "SoftObjectProperty") {
            return PropValue(rd.fstring());
        }
        if (etype == "ByteProperty") return PropValue(static_cast<int64_t>(rd.u8()));
        if (etype == "StructProperty") {
            if (!struct_type.empty()) {
                PropValue simple;
                if (read_simple_struct(rd, struct_type, simple)) return simple;
                if (struct_type == "Guid") return PropValue(rd.guid());
            }
            return PropValue(read_properties(rd, full, depth + 1));
        }
        throw SaveError("Unsupported element type " + etype);
    }

    PropValue read_array(Reader& rd, const std::string& inner, const std::string& full, int depth) {
        int32_t n = rd.i32();
        if (n < 0 || n > 5'000'000) {
            throw SaveError("Bad array count " + std::to_string(n));
        }
        if (inner == "StructProperty") {
            rd.fstring();
            rd.fstring();
            rd.i64();
            std::string stype = rd.fstring();
            rd.guid();
            rd.u8();
            PropArray out;
            out.reserve(static_cast<size_t>(std::min<int32_t>(n, 65536)));
            for (int32_t i = 0; i < n; ++i) {
                out.push_back(read_element(rd, "StructProperty", full, stype, depth));
            }
            return PropValue(std::move(out));
        }
        if (inner == "ByteProperty") {
            const uint8_t* ptr = rd.raw_ptr(n);
            PropArray out;
            out.reserve(static_cast<size_t>(n));
            for (int32_t i = 0; i < n; ++i) {
                out.emplace_back(static_cast<int64_t>(ptr[i]));
            }
            return PropValue(std::move(out));
        }
        PropArray out;
        out.reserve(static_cast<size_t>(std::min<int32_t>(n, 65536)));
        for (int32_t i = 0; i < n; ++i) {
            out.push_back(read_element(rd, inner, full, "", depth));
        }
        return PropValue(std::move(out));
    }

    PropValue read_value(Reader& rd, const std::string& ptype, const std::string& extra, int64_t size, size_t /*end*/, const std::string& full, int depth) {
        if (ptype == "IntProperty") return PropValue(static_cast<int64_t>(rd.i32()));
        if (ptype == "UInt32Property") return PropValue(static_cast<int64_t>(rd.u32()));
        if (ptype == "Int64Property") return PropValue(rd.i64());
        if (ptype == "UInt64Property") return PropValue(rd.u64());
        if (ptype == "Int16Property") return PropValue(static_cast<int64_t>(rd.i16()));
        if (ptype == "UInt16Property") return PropValue(static_cast<int64_t>(rd.u16()));
        if (ptype == "Int8Property") return PropValue(static_cast<int64_t>(rd.i8()));
        if (ptype == "FloatProperty") return PropValue(rd.f32());
        if (ptype == "DoubleProperty") return PropValue(rd.f64());
        if (ptype == "StrProperty" || ptype == "NameProperty" ||
            ptype == "SoftObjectProperty" || ptype == "ObjectProperty") {
            return PropValue(rd.fstring());
        }
        if (ptype == "EnumProperty") return PropValue(rd.fstring());
        if (ptype == "ByteProperty") {
            if (extra.empty() || extra == "None") {
                return PropValue(static_cast<int64_t>(rd.u8()));
            }
            return size != 1 ? PropValue(rd.fstring()) : PropValue(static_cast<int64_t>(rd.u8()));
        }
        if (ptype == "StructProperty") {
            return read_struct(rd, extra, full, depth);
        }
        if (ptype == "ArrayProperty") {
            return read_array(rd, extra, full, depth);
        }
        if (ptype == "SetProperty") {
            rd.i32();
            int32_t n = rd.i32();
            if (n < 0 || n > 5'000'000) throw SaveError("Bad set count " + std::to_string(n));
            PropArray out;
            out.reserve(static_cast<size_t>(std::min<int32_t>(n, 65536)));
            for (int32_t i = 0; i < n; ++i) {
                out.push_back(read_element(rd, extra, full, "", depth));
            }
            return PropValue(std::move(out));
        }
        if (ptype == "MapProperty") {
            size_t comma = extra.find(',');
            if (comma == std::string::npos) throw SaveError("Malformed MapProperty types");
            std::string kt = extra.substr(0, comma);
            std::string vt = extra.substr(comma + 1);
            rd.i32();
            int32_t n = rd.i32();
            if (n < 0 || n > 5'000'000) throw SaveError("Bad map count " + std::to_string(n));
            PropMap out;
            out.reserve(static_cast<size_t>(std::min<int32_t>(n, 65536)));
            for (int32_t i = 0; i < n; ++i) {
                PropValue k = read_element(rd, kt, full, "", depth);
                PropValue v = read_element(rd, vt, full, "", depth);
                out.emplace_back(std::move(k), std::move(v));
            }
            return PropValue(std::move(out));
        }
        return PropValue(rd.raw_vec(size));
    }
};

// ============================================================================
// Fallback scanner, string extraction, and SH2 EndingsComponent
// ============================================================================

std::vector<ExtractedString> extract_strings(const uint8_t* data, size_t len, size_t limit = 200'000) {
    std::vector<ExtractedString> out;
    size_t i = 0;
    while (i < len && out.size() < limit) {
        if (data[i] >= 0x20 && data[i] <= 0x7E) {
            size_t start = i;
            while (i < len && data[i] >= 0x20 && data[i] <= 0x7E) ++i;
            if (i - start >= 4) {
                out.push_back({start, "ascii", std::string(reinterpret_cast<const char*>(data + start), i - start)});
            }
        } else {
            ++i;
        }
    }

    i = 0;
    while (i + 1 < len && out.size() < limit * 2) {
        if (data[i] >= 0x20 && data[i] <= 0x7E && data[i + 1] == 0x00) {
            size_t start = i;
            std::string s;
            while (i + 1 < len && data[i] >= 0x20 && data[i] <= 0x7E && data[i + 1] == 0x00) {
                s.push_back(static_cast<char>(data[i]));
                i += 2;
            }
            if (s.size() >= 4) {
                out.push_back({start, "utf16", std::move(s)});
            }
        } else {
            ++i;
        }
    }

    // Also catch odd-aligned UTF-16LE runs if any were missed when an odd byte preceded them:
    // Notice in regex finditer `(?:[\x20-\x7e]\x00){4,}`, scanning byte-by-byte above already
    // advances `i += 1` on non-matches and `i += 2*k` on matches (after which data[i..i+1] is NOT a match),
    // except if data[i] was 0x00 and data[i+1] starts a UTF-16 run (`++i` handles that cleanly!).

    std::sort(out.begin(), out.end(), [](const ExtractedString& a, const ExtractedString& b) {
        if (a.offset != b.offset) return a.offset < b.offset;
        if (a.encoding != b.encoding) return a.encoding < b.encoding;
        return a.text < b.text;
    });
    return out;
}

std::pair<std::string, std::string> hexdump(const uint8_t* data, size_t len, size_t off, size_t before = 16, size_t after = 64) {
    size_t a = off > before ? (off - before) : 0;
    size_t b = std::min(len, off + after);
    static constexpr char HEX[] = "0123456789ABCDEF";
    std::string hx, asc;
    if (b > a) {
        hx.reserve((b - a) * 3);
        asc.reserve(b - a);
    }
    for (size_t i = a; i < b; ++i) {
        if (i > a) hx.push_back(' ');
        uint8_t x = data[i];
        hx.push_back(HEX[x >> 4]);
        hx.push_back(HEX[x & 0x0F]);
        asc.push_back((x >= 32 && x < 127) ? static_cast<char>(x) : '.');
    }
    return {std::move(hx), std::move(asc)};
}

std::optional<Prop> try_decode_at(const uint8_t* data, size_t len, size_t name_off) {
    if (name_off < 4) return std::nullopt;
    size_t start = name_off - 4;
    try {
        GvasParser gp(data, len);
        gp.r.p = start;
        std::string name = gp.r.fstring();
        if (name.empty() || name == "None") return std::nullopt;
        std::string ptype = gp.r.fstring();
        if (ptype.size() < 8 || ptype.compare(ptype.size() - 8, 8, "Property") != 0) {
            return std::nullopt;
        }
        int64_t size = gp.r.i64();
        if (size < 0 || size > (1 << 20)) return std::nullopt;
        Prop prop = gp.read_property_body(gp.r, name, ptype, size, start, "", 0);
        if (!prop.value.is_none() || ptype == "BoolProperty") {
            return prop;
        }
    } catch (...) {
    }
    return std::nullopt;
}

std::vector<ScanHit> scan_keys(const uint8_t* data, size_t len, const std::vector<std::string>& keys) {
    std::vector<ScanHit> hits;
    for (const auto& key : keys) {
        if (key.empty()) continue;
        // ASCII pattern
        {
            const auto* pat = reinterpret_cast<const uint8_t*>(key.data());
            size_t plen = key.size();
            size_t pos = 0;
            while (pos < len) {
                ptrdiff_t i = find_bytes(data, len, pat, plen, pos);
                if (i < 0) break;
                size_t idx = static_cast<size_t>(i);
                pos = idx + 1;
                auto [hx, asc] = hexdump(data, len, idx);
                hits.push_back({key, idx, "ascii", std::move(hx), std::move(asc), try_decode_at(data, len, idx)});
            }
        }
        // UTF-16LE pattern
        {
            std::vector<uint8_t> pat;
            pat.reserve(key.size() * 2);
            for (unsigned char c : key) {
                pat.push_back(c);
                pat.push_back(0);
            }
            size_t pos = 0;
            while (pos < len) {
                ptrdiff_t i = find_bytes(data, len, pat.data(), pat.size(), pos);
                if (i < 0) break;
                size_t idx = static_cast<size_t>(i);
                pos = idx + 1;
                auto [hx, asc] = hexdump(data, len, idx);
                hits.push_back({key, idx, "utf16", std::move(hx), std::move(asc), try_decode_at(data, len, idx)});
            }
        }
    }
    std::stable_sort(hits.begin(), hits.end(), [](const ScanHit& a, const ScanHit& b) {
        return a.offset < b.offset;
    });
    return hits;
}

std::pair<std::vector<Prop>, std::vector<std::string>> extract_ending_slots(const uint8_t* gvas, size_t len) {
    std::vector<std::string> notes;
    std::vector<Prop> out_props;

    static constexpr uint8_t ec_tok[] = {
        0x11, 0x00, 0x00, 0x00,
        'E','n','d','i','n','g','s','C','o','m','p','o','n','e','n','t', 0x00};
    ptrdiff_t i = find_bytes(gvas, len, ec_tok, sizeof(ec_tok));
    if (i < 0) {
        return {out_props, {"EndingsComponent not found"}};
    }

    static constexpr uint8_t none_tok[] = {0x05, 0x00, 0x00, 0x00, 'N', 'o', 'n', 'e', 0x00};
    ptrdiff_t n = find_bytes(gvas, len, none_tok, sizeof(none_tok), static_cast<size_t>(i));
    if (n < 0) {
        return {out_props, {"EndingsComponent property terminator not found"}};
    }

    GvasParser gp(gvas, len);
    Reader& r = gp.r;
    r.p = static_cast<size_t>(n) + sizeof(none_tok) + 4 + 4;
    if (r.p > len) {
        return {out_props, {"EndingsComponent truncated"}};
    }

    const auto& slot_map = get_slot_map();
    for (int slot = 1; slot <= ENDING_SLOT_COUNT; ++slot) {
        size_t start = r.p;
        if (r.p + 4 > len) break;
        int32_t slen = read_i32_le(gvas + r.p);
        if (slen <= 0 || slen > 64 || r.p + 4 + static_cast<size_t>(slen) > len) break;
        std::string_view sname(reinterpret_cast<const char*>(gvas + r.p + 4), static_cast<size_t>(slen - 1));
        if (sname != "Value" && sname != "None") break;

        PropStruct d;
        try {
            d = gp.read_properties(r, "EndingsComponent", 0);
            if (r.p + 4 > len) {
                throw SaveError("Unexpected end of slot trailer");
            }
            r.p += 4;
        } catch (const SaveError& e) {
            notes.push_back("slot " + std::to_string(slot) + ": SaveError: " + e.what());
            break;
        } catch (const std::exception& e) {
            notes.push_back("slot " + std::to_string(slot) + ": Exception: " + e.what());
            break;
        }

        if (d.empty() || gp.props.empty() || gp.props.back().name != "Value") {
            continue;
        }
        const Prop& inner = gp.props.back();
        std::string name;
        std::string conf;

        if (inner.type == "EnumProperty") {
            // Match ^ESH(.+)EndingFactorValue$
            const std::string& ex = inner.extra;
            static constexpr std::string_view pfx = "ESH";
            static constexpr std::string_view sfx = "EndingFactorValue";
            if (ex.size() > pfx.size() + sfx.size() &&
                ex.compare(0, pfx.size(), pfx) == 0 &&
                ex.compare(ex.size() - sfx.size(), sfx.size(), sfx) == 0) {
                name = ex.substr(pfx.size(), ex.size() - pfx.size() - sfx.size());
                conf = "confirmed (enum type)";
            }
        } else {
            for (const auto& sm : slot_map) {
                if (sm.slot == slot) {
                    name = sm.name;
                    conf = sm.confidence;
                    break;
                }
            }
        }

        if (name.empty()) {
            name = "UnmappedEndingSlot" + std::to_string(slot);
            conf = "unmapped";
            notes.push_back("slot " + std::to_string(slot) + " holds " + inner.type + " value " +
                            repr_value(inner.value) + " but is not mapped to a factor");
        }

        std::string extra_note = "slot " + std::to_string(slot) + "; " + conf;
        if (!inner.extra.empty()) {
            extra_note += "; " + inner.extra;
        }
        out_props.push_back(Prop{name, inner.type, inner.value, start, "EndingsComponent", std::move(extra_note)});
    }
    return {std::move(out_props), std::move(notes)};
}

} // namespace

// ============================================================================
// Public helpers & API
// ============================================================================

const std::vector<SlotMapping>& get_slot_map() {
    static const std::vector<SlotMapping> kMap = {
        { 2, "CityOWNeelysBarMessage", "confirmed"},
        { 3, "PlaythroughStompedDeadEnemies", "confirmed"},
        { 4, "AngelasKnifeInvestigation", "confirmed"},
        { 8, "HotelFWListenedSickbedConversation", "confirmed"},
        { 9, "WestCityFWInteractedAllAtHeavensNight", "confirmed"},
        {10, "WestCityFWMariaRedirectionsComments", "confirmed"},
        {11, "WestCityFWMariaInteractions", "confirmed"},
        {12, "HospitalFWLyingMariaInteractions", "confirmed"},
        {13, "LabyrinthMariaRooms", "confirmed"},
        {15, "HotelFWKilledAllDefenselessEnemies", "confirmed"},
        {16, "PlaythroughKilledEnemies", "confirmed"},
        {17, "MaryItemsInvestigation", "confirmed"},
        {18, "PlaythroughMariaReceivedDamage", "confirmed"},
        {19, "PlaythroughHealingExcess", "confirmed"},
        {20, "PlaythroughBadHealth", "confirmed"},
    };
    return kMap;
}

bool name_matches(const std::string& actual, const std::string& key) {
    if (actual == key) return true;
    if (actual.size() <= key.size() + 1) return false;
    if (actual.compare(0, key.size(), key) != 0 || actual[key.size()] != '_') return false;
    std::string_view rest(actual.data() + key.size() + 1, actual.size() - key.size() - 1);
    size_t pos = 0;
    while (pos < rest.size() && rest[pos] >= '0' && rest[pos] <= '9') {
        ++pos;
    }
    if (pos == 0) return false;
    if (pos == rest.size()) return true;
    if (rest[pos] != '_' || rest.size() - (pos + 1) != 32) return false;
    for (size_t i = pos + 1; i < rest.size(); ++i) {
        char c = rest[i];
        bool hex = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f');
        if (!hex) return false;
    }
    return true;
}

PropValue simplify(const PropValue& v) {
    if (v.is_struct()) {
        const auto& st = std::get<PropStruct>(v.data);
        if (st.size() == 1 && st[0].first == "value") {
            return simplify(st[0].second);
        }
        PropStruct out;
        out.reserve(st.size());
        for (const auto& [k, val] : st) {
            out.emplace_back(k, simplify(val));
        }
        return PropValue(std::move(out));
    }
    if (v.is_array()) {
        const auto& arr = std::get<PropArray>(v.data);
        PropArray out;
        out.reserve(arr.size());
        for (const auto& x : arr) out.push_back(simplify(x));
        return PropValue(std::move(out));
    }
    if (v.is_map()) {
        const auto& mp = std::get<PropMap>(v.data);
        PropMap out;
        out.reserve(mp.size());
        for (const auto& [k, val] : mp) out.emplace_back(simplify(k), simplify(val));
        return PropValue(std::move(out));
    }
    return v;
}

std::string repr_value(const PropValue& v) {
    if (v.is_none()) return "None";
    if (v.is_bool()) return std::get<bool>(v.data) ? "True" : "False";
    if (v.is_int()) return std::to_string(std::get<int64_t>(v.data));
    if (v.is_uint()) return std::to_string(std::get<uint64_t>(v.data));
    if (v.is_double()) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.6g", std::get<double>(v.data));
        return buf;
    }
    if (v.is_string()) {
        return "'" + std::get<std::string>(v.data) + "'";
    }
    if (v.is_bytes()) {
        return "<" + std::to_string(std::get<PropBytes>(v.data).size()) + " raw bytes>";
    }
    if (v.is_array()) {
        const auto& arr = std::get<PropArray>(v.data);
        std::string s = "[";
        for (size_t i = 0; i < arr.size() && i < 12; ++i) {
            if (i) s += ", ";
            s += repr_value(arr[i]);
        }
        if (arr.size() > 12) s += ", ...";
        s += "]";
        return s;
    }
    if (v.is_map()) {
        const auto& mp = std::get<PropMap>(v.data);
        std::string s = "[";
        for (size_t i = 0; i < mp.size() && i < 8; ++i) {
            if (i) s += ", ";
            s += "(" + repr_value(mp[i].first) + ", " + repr_value(mp[i].second) + ")";
        }
        if (mp.size() > 8) s += ", ...";
        s += "]";
        return s;
    }
    if (v.is_struct()) {
        const auto& st = std::get<PropStruct>(v.data);
        std::string s = "{";
        for (size_t i = 0; i < st.size() && i < 8; ++i) {
            if (i) s += ", ";
            s += "'" + st[i].first + "': " + repr_value(st[i].second);
        }
        if (st.size() > 8) s += ", ...";
        s += "}";
        return s;
    }
    return "?";
}

const Prop* ParsedSave::lookup(const std::string& key) const {
    for (const auto& p : props) {
        if (name_matches(p.name, key)) {
            return &p;
        }
    }
    for (const auto& h : hits) {
        if (h.key == key && h.decoded.has_value()) {
            return &(*h.decoded);
        }
    }
    return nullptr;
}

std::map<std::string, PropValue> ParsedSave::values(const std::vector<std::string>& keys) const {
    std::map<std::string, PropValue> out;
    for (const auto& k : keys) {
        if (const Prop* p = lookup(k)) {
            out[k] = simplify(p->value);
        }
    }
    if (!extras.empty()) {
        static constexpr std::pair<const char*, const char*> kEndings[] = {
            {"EndingLeave", "Leave"},
            {"EndingMaria", "Maria"},
            {"EndingInWater", "In Water"},
        };
        PropArray seen;
        for (auto [ek, label] : kEndings) {
            auto it = extras.find(ek);
            if (it != extras.end() && it->second > 0) {
                seen.emplace_back(std::string(label));
            }
        }
        out["AlreadySeenEndings"] = PropValue(std::move(seen));
        auto ufo_it = extras.find("EndingUFO");
        if (ufo_it != extras.end()) {
            out["UFOEnding"] = PropValue(ufo_it->second > 0);
        }
    }
    return out;
}

std::map<std::string, uint32_t> read_uca_endings(const std::wstring& wpath) {
    std::map<std::string, uint32_t> out;
    std::vector<uint8_t> d;
    if (!try_read_file_readonly_silent(wpath, d) || d.empty()) {
        return out;
    }
    static constexpr const char* KEYS[] = {
        "EndingLeave", "EndingMaria", "EndingInWater", "EndingRebirth", "EndingDog", "EndingUFO"};
    for (const char* key : KEYS) {
        int32_t tlen = static_cast<int32_t>(std::strlen(key) + 1);
        std::vector<uint8_t> tok(4 + static_cast<size_t>(tlen));
        std::memcpy(tok.data(), &tlen, 4);
        std::memcpy(tok.data() + 4, key, static_cast<size_t>(tlen)); // includes trailing '\0'

        ptrdiff_t i = find_bytes(d.data(), d.size(), tok.data(), tok.size());
        if (i < 0) continue;
        size_t j = static_cast<size_t>(i) + tok.size();
        if (j + tok.size() <= d.size() && std::memcmp(d.data() + j, tok.data(), tok.size()) == 0) {
            j += tok.size();
        }
        if (j + 4 <= d.size()) {
            out[key] = read_u32_le(d.data() + j);
        }
    }
    return out;
}

std::map<std::string, uint32_t> read_persistent_endings(const std::wstring& wpath) {
    std::map<std::string, uint32_t> out;
    std::vector<uint8_t> d;
    if (!try_read_file_readonly_silent(wpath, d) || d.empty()) {
        return out;
    }
    auto [gvas_opt, _] = decompress_container(d.data(), d.size());
    if (!gvas_opt.has_value()) return out;
    try {
        GvasParser gp(gvas_opt->data(), gvas_opt->size());
        gp.parse();
        static constexpr std::pair<const char*, const char*> MAPPING[] = {
            {"bHasSeenLeaveEnding", "EndingLeave"},
            {"bHasSeenMariaEnding", "EndingMaria"},
            {"bHasSeenInWaterEnding", "EndingInWater"},
            {"bHasSeenRebirthEnding", "EndingRebirth"},
            {"bHasSeenDogEnding", "EndingDog"},
            {"bHasSeenUFOEnding", "EndingUFO"},
        };
        for (const auto& p : gp.props) {
            if (!p.value.is_bool()) continue;
            for (auto [src_k, dst_k] : MAPPING) {
                if (p.name == src_k) {
                    out[dst_k] = std::get<bool>(p.value.data) ? 1u : 0u;
                    break;
                }
            }
        }
    } catch (...) {
    }
    return out;
}

ParsedSave load_save(const std::wstring& wpath, const std::vector<std::string>& keys) {
    std::vector<uint8_t> data = read_file_readonly(wpath);
    if (data.size() < 16) {
        throw SaveError("The file is empty or too small to be a save file.");
    }

    ParsedSave ps;
    ps.wpath = wpath;
    ps.path = wide_to_utf8(wpath);
    ps.size = data.size();

    std::optional<std::vector<uint8_t>> gvas;
    if (auto sh2 = parse_sh2_container(data.data(), data.size())) {
        gvas = std::move(sh2->first);
        ps.container = "SH2 slot container (YDBx + zlib)";
        ps.meta = std::move(sh2->second);
    } else {
        auto [g_opt, cont] = decompress_container(data.data(), data.size());
        gvas = std::move(g_opt);
        ps.container = std::move(cont);
    }

    const uint8_t* scan_ptr = gvas.has_value() ? gvas->data() : data.data();
    size_t scan_len = gvas.has_value() ? gvas->size() : data.size();
    ps.data_len = scan_len;

    if (gvas.has_value()) {
        try {
            GvasParser gp(gvas->data(), gvas->size());
            gp.parse();
            ps.header = std::move(gp.header);
            ps.props = std::move(gp.props);
            ps.parse_errors = std::move(gp.errors);
        } catch (const SaveError& e) {
            ps.parse_errors.push_back(std::string("Header: ") + e.what());
        } catch (const std::exception& e) {
            ps.parse_errors.push_back(std::string("Header: Exception: ") + e.what());
        }

        try {
            auto [slot_props, notes] = extract_ending_slots(gvas->data(), gvas->size());
            ps.props.insert(ps.props.end(), slot_props.begin(), slot_props.end());
            ps.slot_notes = std::move(notes);
        } catch (const std::exception& e) {
            ps.slot_notes.push_back(std::string("EndingsComponent decode failed: ") + e.what());
        }

        std::wstring save_dir = get_parent_dir(wpath);
        auto uca = read_uca_endings(join_path(save_dir, L"UcaSave.sav"));
        auto pers = read_persistent_endings(join_path(save_dir, L"PersistentData.sav"));
        std::map<std::string, uint32_t> merged = std::move(uca);
        for (const auto& [k, v] : pers) {
            auto it = merged.find(k);
            if (it == merged.end() || v > it->second) {
                merged[k] = v;
            }
        }
        ps.extras = std::move(merged);
    } else {
        ps.parse_errors.emplace_back("Not a readable GVAS container; only the raw fallback scan was run.");
    }

    std::vector<std::string> scan_key_list = keys;
    scan_key_list.emplace_back("EndingsComponent");
    scan_key_list.emplace_back("EndingFactorValue");
    scan_key_list.emplace_back("SeenEndings");
    scan_key_list.emplace_back("ESHEndingType");

    ps.hits = scan_keys(scan_ptr, scan_len, scan_key_list);
    ps.strings = extract_strings(scan_ptr, scan_len);

    if (!gvas.has_value() && ps.hits.empty()) {
        throw SaveError("This does not look like a Silent Hill 2 GVAS save (corrupted or unsupported compression).");
    }
    return ps;
}

ParsedSave load_save_utf8(const std::string& utf8_path, const std::vector<std::string>& keys) {
    return load_save(utf8_to_wide(utf8_path), keys);
}

} // namespace sh2
