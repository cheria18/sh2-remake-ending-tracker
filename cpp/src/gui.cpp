#include "gui.hpp"
#include "resource.h"

#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace sh2 {

namespace {

constexpr UINT_PTR TIMER_POLL = 1;
constexpr UINT_PTR TIMER_DEBOUNCE = 2;
constexpr UINT_PTR TIMER_TEMP_STATUS = 3;

enum ControlId : int {
    CID_NONE = 0,
    CID_BTN_OPEN = 1,
    CID_BTN_FOLDER = 2,
    CID_BTN_QUICK = 3,
    CID_BTN_RELOAD = 4,
    CID_CHK_WATCH = 5,
    CID_DROPDOWN_BTN = 6,
    CID_TAB_STATS = 7,
    CID_TAB_DEBUG = 8,
    CID_SEARCH_BOX = 9,
    CID_SEARCH_CLEAR = 10,
    CID_FACTOR_BASE = 100,   // 100..150 hoverable factor rows for tooltips
    CID_SLOT_ITEM_BASE = 500 // 500..500+N slot items in dropdown
};

D2D1_COLOR_F hex_color(uint32_t rgb, float a = 1.0f) {
    return D2D1::ColorF(
        static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
        static_cast<float>(rgb & 0xFF) / 255.0f,
        a);
}

const D2D1_COLOR_F COL_BG          = hex_color(0x17191C);
const D2D1_COLOR_F COL_CARD        = hex_color(0x22262A);
const D2D1_COLOR_F COL_CARD_ALT    = hex_color(0x1C1F23);
const D2D1_COLOR_F COL_CARD_HOVER  = hex_color(0x282D33);
const D2D1_COLOR_F COL_BORDER      = hex_color(0x343A40);
const D2D1_COLOR_F COL_BANNER_TOP  = hex_color(0x2A2E33);
const D2D1_COLOR_F COL_BANNER_BOT  = hex_color(0x1D2024);
const D2D1_COLOR_F COL_BANNER_BDR  = hex_color(0x3C434A);
const D2D1_COLOR_F COL_BTN         = hex_color(0x2C3237);
const D2D1_COLOR_F COL_BTN_HOVER   = hex_color(0x373E44);
const D2D1_COLOR_F COL_BTN_BDR     = hex_color(0x424950);
const D2D1_COLOR_F COL_BTN_BDR_HOV = hex_color(0x6B747C);
const D2D1_COLOR_F COL_TEXT        = hex_color(0xD6D9DC);
const D2D1_COLOR_F COL_H1          = hex_color(0xF1F3F4);
const D2D1_COLOR_F COL_H2          = hex_color(0xAEB4BA);
const D2D1_COLOR_F COL_MUTED       = hex_color(0x8B9299);
const D2D1_COLOR_F COL_DISABLED    = hex_color(0x5B6168);
const D2D1_COLOR_F COL_BAR_TRACK   = hex_color(0x15171A);
const D2D1_COLOR_F COL_HDR_BG      = hex_color(0x262B30);
const D2D1_COLOR_F COL_LEAVE       = hex_color(0x6FA8DC);
const D2D1_COLOR_F COL_MARIA       = hex_color(0xE06C8B);
const D2D1_COLOR_F COL_WATER       = hex_color(0x4FC3B0);
const D2D1_COLOR_F COL_PENALTY     = hex_color(0xE0A030);
const D2D1_COLOR_F COL_NEUTRAL     = hex_color(0x6B7078);

D2D1_COLOR_F ending_color(const std::string& ending) {
    if (ending == LEAVE) return COL_LEAVE;
    if (ending == MARIA) return COL_MARIA;
    if (ending == WATER) return COL_WATER;
    return COL_NEUTRAL;
}

bool pt_in_rect(float x, float y, const D2D1_RECT_F& r) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

std::wstring basename_w(const std::wstring& p) {
    size_t pos = p.find_last_of(L"\\/");
    return pos == std::wstring::npos ? p : p.substr(pos + 1);
}

std::wstring dirname_w(const std::wstring& p) {
    size_t pos = p.find_last_of(L"\\/");
    return pos == std::wstring::npos ? L"" : p.substr(0, pos);
}

std::wstring lower_w(std::wstring s) {
    for (wchar_t& c : s) {
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
    }
    return s;
}

std::string lower_u8(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

void enable_dark_title_bar(HWND hwnd) {
    BOOL dark = TRUE;
    if (FAILED(DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark)))) {
        DwmSetWindowAttribute(hwnd, 19, &dark, sizeof(dark));
    }
}

void collect_sav_files(const std::wstring& dir, bool recursive, int depth, std::vector<SaveSlotEntry>& out) {
    if (dir.empty() || depth > 5) return;
    std::wstring pattern = dir;
    if (pattern.back() != L'\\' && pattern.back() != L'/') pattern += L'\\';
    std::wstring base = pattern;
    pattern += L"*";

    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (hFind == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        std::wstring full = base + name;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (recursive) {
                collect_sav_files(full, true, depth + 1, out);
            }
        } else {
            std::wstring lw = lower_w(name);
            if (lw.size() > 4 && lw.compare(lw.size() - 4, 4, L".sav") == 0) {
                uint64_t mt = (static_cast<uint64_t>(fd.ftLastWriteTime.dwHighDateTime) << 32) |
                              fd.ftLastWriteTime.dwLowDateTime;
                uint64_t sz = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
                bool is_slot = lw.rfind(L"savegamedata", 0) == 0;
                out.push_back(SaveSlotEntry{std::move(full), std::move(name), mt, sz, is_slot});
            }
        }
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
}

std::wstring format_info_value(const std::map<std::string, PropValue>& vals, const std::string& key) {
    auto it = vals.find(key);
    if (it == vals.end() || it->second.is_none()) {
        return utf8_to_wide(NOT_TRIGGERED);
    }
    const PropValue& v = it->second;
    if (v.is_array()) {
        const auto& arr = std::get<PropArray>(v.data);
        if (arr.empty()) return L"(none seen yet)";
        std::string joined;
        for (size_t i = 0; i < arr.size(); ++i) {
            if (i) joined += ", ";
            if (arr[i].is_string()) joined += std::get<std::string>(arr[i].data);
            else joined += repr_value(arr[i]);
        }
        return joined.empty() ? L"(empty)" : utf8_to_wide(joined);
    }
    if (v.is_bool()) {
        return std::get<bool>(v.data) ? L"True" : L"False";
    }
    if (v.is_string()) {
        const auto& s = std::get<std::string>(v.data);
        return s.empty() ? L"(empty)" : utf8_to_wide(s);
    }
    return utf8_to_wide(repr_value(v));
}

} // namespace

// ============================================================================
// AppWindow lifecycle & setup
// ============================================================================

AppWindow::AppWindow() {
    m_score = calculate({});
    m_statusText = L"Ready — open or drop a Silent Hill 2 Remake .sav file.";
}

AppWindow::~AppWindow() {
    discard_render_target();
}

bool AppWindow::init_d2d() {
    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2dFactory.GetAddressOf());
    if (FAILED(hr)) return false;

    hr = DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(m_dwrite.GetAddressOf()));
    if (FAILED(hr)) return false;

    auto make_fmt = [&](const wchar_t* family, float pt, DWRITE_FONT_WEIGHT weight,
                        bool wrap, Microsoft::WRL::ComPtr<IDWriteTextFormat>& out) -> bool {
        float dip_size = pt * (96.0f / 72.0f); // match Qt point sizes in DIPs
        HRESULT r = m_dwrite->CreateTextFormat(
            family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            dip_size, L"en-us", out.GetAddressOf());
        if (FAILED(r)) return false;
        out->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (!wrap) {
            Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
            if (SUCCEEDED(m_dwrite->CreateEllipsisTrimmingSign(out.Get(), ellipsis.GetAddressOf()))) {
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                out->SetTrimming(&trim, ellipsis.Get());
            }
        }
        return true;
    };

    if (!make_fmt(L"Segoe UI", 10.0f, DWRITE_FONT_WEIGHT_NORMAL, true, m_fmtBody)) return false;
    if (!make_fmt(L"Segoe UI", 10.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, false, m_fmtBodyBold)) return false;
    if (!make_fmt(L"Segoe UI", 8.5f, DWRITE_FONT_WEIGHT_NORMAL, true, m_fmtSmall)) return false;
    if (!make_fmt(L"Segoe UI", 9.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, false, m_fmtBadge)) return false;
    if (!make_fmt(L"Segoe UI", 20.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, false, m_fmtH1)) return false;
    if (!make_fmt(L"Segoe UI", 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, false, m_fmtH2)) return false;
    if (!make_fmt(L"Segoe UI", 30.0f, DWRITE_FONT_WEIGHT_BOLD, false, m_fmtScore)) return false;
    if (!make_fmt(L"Consolas", 9.0f, DWRITE_FONT_WEIGHT_NORMAL, false, m_fmtMono)) return false;

    m_fmtBadge->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    m_fmtBadge->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    return true;
}

bool AppWindow::create(HINSTANCE hInstance, int nCmdShow, const std::wstring& initial_file) {
    m_hInst = hInstance;
    if (!init_d2d()) return false;

    static constexpr const wchar_t* kClassName = L"SH2EndingTrackerNativeWnd";
    HICON hIconBig = static_cast<HICON>(LoadImageW(
        hInstance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    HICON hIconSmall = static_cast<HICON>(LoadImageW(
        hInstance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = AppWindow::WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = hIconBig;
    wc.hIconSm = hIconSmall;
    wc.hbrBackground = nullptr; // Direct2D paints entire client area (zero flicker)
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    // Determine system/monitor DPI for initial window size (1120x840 DIPs)
    HDC screen = GetDC(nullptr);
    UINT init_dpi = screen ? static_cast<UINT>(GetDeviceCaps(screen, LOGPIXELSX)) : 96u;
    if (screen) ReleaseDC(nullptr, screen);
    if (init_dpi == 0) init_dpi = 96;
    m_dpi = init_dpi;

    int init_w = MulDiv(1120, static_cast<int>(m_dpi), 96);
    int init_h = MulDiv(840, static_cast<int>(m_dpi), 96);

    m_hwnd = CreateWindowExW(
        WS_EX_ACCEPTFILES,
        kClassName,
        L"SH2 Remake Ending Tracker",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT,
        init_w, init_h,
        nullptr, nullptr, hInstance, this);
    if (!m_hwnd) return false;

    UINT wnd_dpi = GetDpiForWindow(m_hwnd);
    if (wnd_dpi > 0 && wnd_dpi != m_dpi) {
        m_dpi = wnd_dpi;
        SetWindowPos(
            m_hwnd, nullptr, 0, 0,
            MulDiv(1120, static_cast<int>(m_dpi), 96),
            MulDiv(840, static_cast<int>(m_dpi), 96),
            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    enable_dark_title_bar(m_hwnd);
    DragAcceptFiles(m_hwnd, TRUE);

    // Pre-populate slot list from default SH2 save folder if present (read-only metadata scan)
    std::wstring def_root = default_save_root();
    if (!def_root.empty()) {
        DWORD attr = GetFileAttributesW(def_root.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
            scan_folder_slots(def_root, true);
        }
    }

    ShowWindow(m_hwnd, nCmdShow);
    UpdateWindow(m_hwnd);

    if (!initial_file.empty()) {
        DWORD attr = GetFileAttributesW(initial_file.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            load_save_file(initial_file, false);
        }
    }
    return true;
}

int AppWindow::message_loop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

bool AppWindow::ensure_render_target() {
    if (m_rt) return true;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    D2D1_SIZE_U sz = D2D1::SizeU(
        static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left)),
        static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top)));
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties();
    props.dpiX = static_cast<float>(m_dpi);
    props.dpiY = static_cast<float>(m_dpi);

    HRESULT hr = m_d2dFactory->CreateHwndRenderTarget(
        props,
        D2D1::HwndRenderTargetProperties(m_hwnd, sz),
        m_rt.GetAddressOf());
    if (FAILED(hr)) return false;

    m_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    hr = m_rt->CreateSolidColorBrush(COL_TEXT, m_brush.GetAddressOf());
    return SUCCEEDED(hr);
}

void AppWindow::discard_render_target() {
    m_brush.Reset();
    m_rt.Reset();
}

void AppWindow::update_dpi(UINT dpi) {
    if (dpi == 0) return;
    m_dpi = dpi;
    if (m_rt) {
        m_rt->SetDpi(static_cast<float>(m_dpi), static_cast<float>(m_dpi));
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

D2D1_SIZE_F AppWindow::client_size_dips() const {
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    return D2D1::SizeF(
        std::max(1.0f, px_to_dip(rc.right - rc.left)),
        std::max(1.0f, px_to_dip(rc.bottom - rc.top)));
}

// ============================================================================
// File / Folder Discovery, Dialogs, and Non-Locking Auto-Watch
// ============================================================================

std::wstring AppWindow::default_save_root() {
    wchar_t buf[MAX_PATH * 2]{};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, static_cast<DWORD>(std::size(buf)));
    if (n == 0 || n >= std::size(buf)) return L"";
    std::wstring root(buf, n);
    if (!root.empty() && root.back() != L'\\') root += L'\\';
    root += L"SilentHill2\\Saved\\SaveGames";
    return root;
}

void AppWindow::scan_folder_slots(const std::wstring& root_dir, bool recursive) {
    std::vector<SaveSlotEntry> found;
    collect_sav_files(root_dir, recursive, 0, found);
    // Sort slot saves (SaveGameData_*.sav) first by newest mtime, then other .sav files by newest mtime
    std::sort(found.begin(), found.end(), [](const SaveSlotEntry& a, const SaveSlotEntry& b) {
        if (a.is_slot_save != b.is_slot_save) return a.is_slot_save > b.is_slot_save;
        if (a.mtime_ticks != b.mtime_ticks) return a.mtime_ticks > b.mtime_ticks;
        return a.filename < b.filename;
    });
    m_slots = std::move(found);
    m_currentDir = root_dir;
    m_dropdownScroll = 0.0f;
}

bool AppWindow::query_file_signature(const std::wstring& path, uint64_t& mtime, uint64_t& fsize) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
        return false;
    }
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        return false;
    }
    mtime = (static_cast<uint64_t>(fad.ftLastWriteTime.dwHighDateTime) << 32) | fad.ftLastWriteTime.dwLowDateTime;
    fsize = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
    return true;
}

void AppWindow::open_file_dialog() {
    Microsoft::WRL::ComPtr<IFileOpenDialog> dlg;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST | FOS_DONTADDTORECENT);
        dlg->SetTitle(L"Select Silent Hill 2 Remake save file");
        COMDLG_FILTERSPEC specs[] = {
            {L"Save files (*.sav)", L"*.sav"},
            {L"All files (*.*)", L"*.*"},
        };
        dlg->SetFileTypes(2, specs);
        dlg->SetFileTypeIndex(1);

        std::wstring start_dir = !m_currentPath.empty() ? dirname_w(m_currentPath) : default_save_root();
        if (!start_dir.empty()) {
            Microsoft::WRL::ComPtr<IShellItem> folderItem;
            if (SUCCEEDED(SHCreateItemFromParsingName(start_dir.c_str(), nullptr, IID_PPV_ARGS(&folderItem)))) {
                dlg->SetFolder(folderItem.Get());
            }
        }
        if (SUCCEEDED(dlg->Show(m_hwnd))) {
            Microsoft::WRL::ComPtr<IShellItem> res;
            if (SUCCEEDED(dlg->GetResult(&res))) {
                PWSTR pszPath = nullptr;
                if (SUCCEEDED(res->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
                    std::wstring picked(pszPath);
                    CoTaskMemFree(pszPath);
                    load_save_file(picked, false);
                }
            }
        }
    }
}

void AppWindow::browse_folder_dialog() {
    Microsoft::WRL::ComPtr<IFileOpenDialog> dlg;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_PATHMUSTEXIST | FOS_DONTADDTORECENT);
        dlg->SetTitle(L"Select Silent Hill 2 Remake save folder");

        std::wstring start_dir = !m_currentDir.empty() ? m_currentDir : default_save_root();
        if (!start_dir.empty()) {
            Microsoft::WRL::ComPtr<IShellItem> folderItem;
            if (SUCCEEDED(SHCreateItemFromParsingName(start_dir.c_str(), nullptr, IID_PPV_ARGS(&folderItem)))) {
                dlg->SetFolder(folderItem.Get());
            }
        }
        if (SUCCEEDED(dlg->Show(m_hwnd))) {
            Microsoft::WRL::ComPtr<IShellItem> res;
            if (SUCCEEDED(dlg->GetResult(&res))) {
                PWSTR pszPath = nullptr;
                if (SUCCEEDED(res->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
                    std::wstring dir(pszPath);
                    CoTaskMemFree(pszPath);
                    scan_folder_slots(dir, true);
                    if (m_slots.empty()) {
                        std::wstring msg = L"No .sav files found under:\n" + dir;
                        MessageBoxW(m_hwnd, msg.c_str(), L"No saves found", MB_OK | MB_ICONINFORMATION);
                    } else {
                        load_save_file(m_slots[0].full_path, false);
                        set_temp_status(L"Scanned folder — loaded newest of " + std::to_wstring(m_slots.size()) + L" save(s).", 6000);
                    }
                }
            }
        }
    }
}

void AppWindow::quick_browse_latest() {
    std::wstring root = default_save_root();
    DWORD attr = root.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(root.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        std::wstring msg = L"Could not find:\n" + root + L"\n\nUse \"Open .sav…\" or \"Browse Folder…\" to pick a save location manually.";
        MessageBoxW(m_hwnd, msg.c_str(), L"Save folder not found", MB_OK | MB_ICONINFORMATION);
        return;
    }
    scan_folder_slots(root, true);
    if (m_slots.empty()) {
        std::wstring msg = L"No .sav files under:\n" + root;
        MessageBoxW(m_hwnd, msg.c_str(), L"No saves found", MB_OK | MB_ICONINFORMATION);
        return;
    }
    size_t slot_count = 0;
    for (const auto& s : m_slots) {
        if (s.is_slot_save) ++slot_count;
    }
    size_t pool_count = slot_count > 0 ? slot_count : m_slots.size();
    load_save_file(m_slots[0].full_path, false);
    set_temp_status(L"Loaded newest of " + std::to_wstring(pool_count) + L" save(s) found.", 6000);
}

void AppWindow::poll_watched_file() {
    if (!m_hasFile || m_currentPath.empty()) return;
    uint64_t mt = 0, sz = 0;
    if (!query_file_signature(m_currentPath, mt, sz)) return;
    if (mt != m_lastMtime || sz != m_lastSize) {
        // 400ms debounce so the game finishes flushing the save before our shared read
        SetTimer(m_hwnd, TIMER_DEBOUNCE, 400, nullptr);
    }
}

void AppWindow::set_temp_status(const std::wstring& msg, UINT duration_ms) {
    m_tempStatusText = msg;
    m_hasTempStatus = true;
    SetTimer(m_hwnd, TIMER_TEMP_STATUS, duration_ms, nullptr);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

bool AppWindow::load_save_file(const std::wstring& path, bool quiet) {
    ParsedSave ps;
    try {
        ps = load_save(path, get_ending_keys());
    } catch (const SaveError& e) {
        std::wstring werr = utf8_to_wide(e.what());
        if (quiet) {
            size_t nl = werr.find(L'\n');
            std::wstring first_line = (nl == std::wstring::npos) ? werr : werr.substr(0, nl);
            set_temp_status(L"Auto-watch: " + first_line + L" (will retry)", 5000);
        } else {
            MessageBoxW(m_hwnd, werr.c_str(), L"Cannot load save", MB_OK | MB_ICONWARNING);
        }
        return false;
    } catch (const std::exception& e) {
        if (!quiet) {
            std::wstring werr = L"Exception: " + utf8_to_wide(e.what());
            MessageBoxW(m_hwnd, werr.c_str(), L"Unexpected error", MB_OK | MB_ICONERROR);
        }
        return false;
    }

    m_currentPath = path;
    m_hasFile = true;
    query_file_signature(path, m_lastMtime, m_lastSize);

    // Refresh sibling slot list for the slot selector dropdown
    std::wstring dir = dirname_w(path);
    if (!dir.empty()) {
        scan_folder_slots(dir, false);
    }

    apply_parsed_save(ps);
    InvalidateRect(m_hwnd, nullptr, FALSE);
    return true;
}

void AppWindow::apply_parsed_save(const ParsedSave& ps) {
    m_parsed = ps;
    m_values = ps.values(get_ending_keys());

    std::optional<PropValue> seen;
    auto sit = m_values.find("AlreadySeenEndings");
    if (sit != m_values.end() && !sit->second.is_none()) {
        seen = sit->second;
    }
    m_score = calculate(m_values, seen);

    // Build Debug diagnostics summary matching ui.py DebugTab.show_save
    std::string diag;
    diag += "File: " + ps.path + "\n";
    diag += "File size: " + std::to_string(ps.size) + " bytes   Container: " + ps.container + "\n";
    diag += "Decoded data length: " + std::to_string(ps.data_len) + "\n\n";
    if (ps.header.valid) {
        diag += "SaveGameVersion: " + std::to_string(ps.header.save_game_version) + "\n";
        diag += "PackageVersionUE4: " + std::to_string(ps.header.package_version_ue4) + "\n";
        if (ps.header.package_version_ue5.has_value()) {
            diag += "PackageVersionUE5: " + std::to_string(*ps.header.package_version_ue5) + "\n";
        }
        diag += "EngineVersion: " + ps.header.engine_version + "\n";
        diag += "EngineChangelist: " + std::to_string(ps.header.engine_changelist) + "\n";
        diag += "EngineBranch: " + ps.header.engine_branch + "\n";
        diag += "CustomVersions: " + std::to_string(ps.header.custom_versions.size()) + " entries\n";
        diag += "SaveGameClass: " + ps.header.save_game_class + "\n";
        diag += "PropertiesStartOffset: " + std::to_string(ps.header.properties_start_offset) + "\n";
    }
    if (ps.meta.present) {
        if (ps.meta.save_type.has_value()) diag += "[container] SaveType: " + *ps.meta.save_type + "\n";
        if (ps.meta.save_point.has_value()) diag += "[container] SavePoint: " + *ps.meta.save_point + "\n";
        if (ps.meta.playtime_seconds.has_value()) {
            char buf[64];
            int total_s = static_cast<int>(*ps.meta.playtime_seconds);
            std::snprintf(buf, sizeof(buf), "%.2fs (%dh %02dm %02ds)",
                          *ps.meta.playtime_seconds, total_s / 3600, (total_s % 3600) / 60, total_s % 60);
            diag += std::string("[container] PlaytimeSeconds: ") + buf + "\n";
        }
        diag += "[container] CompressedSize: " + std::to_string(ps.meta.compressed_size) +
                "   UncompressedSize: " + std::to_string(ps.meta.uncompressed_size) + "\n";
    }
    if (!ps.extras.empty()) {
        diag += "[UcaSave / PersistentData] ending flags: {";
        bool first = true;
        for (const auto& [k, v] : ps.extras) {
            if (!first) diag += ", ";
            first = false;
            diag += k + ": " + std::to_string(v);
        }
        diag += "}\n";
    }
    diag += "Parsed properties (recursive): " + std::to_string(ps.props.size()) + "\n";
    for (const auto& n : ps.slot_notes) {
        diag += "[EndingsComponent] " + n + "\n";
    }
    if (!ps.parse_errors.empty()) {
        diag += "\nParse warnings (fallback scanner used where needed):\n";
        for (size_t i = 0; i < ps.parse_errors.size() && i < 50; ++i) {
            diag += "  - " + ps.parse_errors[i] + "\n";
        }
    }
    m_debugDiagText = utf8_to_wide(diag);

    // Pre-build debug rows for fast filtering
    m_allDebugRows.clear();
    m_allDebugRows.reserve(ps.props.size() + std::min<size_t>(ps.strings.size(), 50000));
    char off_buf[32];
    for (const auto& p : ps.props) {
        std::snprintf(off_buf, sizeof(off_buf), "0x%zX", p.offset);
        std::string txt = (p.path.empty() ? "" : (p.path + "/")) + p.name + " = " + repr_value(simplify(p.value));
        if (!p.extra.empty()) txt += "  [" + p.extra + "]";
        m_allDebugRows.push_back(DebugRow{
            L"property",
            utf8_to_wide(off_buf),
            utf8_to_wide(p.type),
            utf8_to_wide(txt),
            lower_u8(txt)});
    }
    for (size_t i = 0; i < ps.strings.size() && i < 50000; ++i) {
        const auto& st = ps.strings[i];
        std::snprintf(off_buf, sizeof(off_buf), "0x%zX", st.offset);
        m_allDebugRows.push_back(DebugRow{
            L"string",
            utf8_to_wide(off_buf),
            utf8_to_wide(st.encoding),
            utf8_to_wide(st.text),
            lower_u8(st.text)});
    }
    rebuild_debug_filter();

    // Build status bar text matching ui.py apply()
    int n_found = 0;
    for (const auto& r : m_score.results) {
        if (r.present) ++n_found;
    }
    std::wstring fname = basename_w(ps.wpath);
    if (n_found == 0) {
        m_statusText = L"No ending data in this file - select a slot save such as SaveGameData_N.sav "
                       L"(PlayerProfile/PersistentData/UcaSave contain none).";
    } else {
        std::wstring sp = ps.meta.save_point.has_value() ? (L" @ " + utf8_to_wide(*ps.meta.save_point)) : L"";
        m_statusText = L"Loaded " + fname + sp + L" — " + std::to_wstring(n_found) + L"/" +
                       std::to_wstring(m_score.results.size()) + L" tracked factors found.";
        bool has_unmapped = false;
        for (const auto& n : ps.slot_notes) {
            if (n.find("not mapped") != std::string::npos) {
                has_unmapped = true;
                break;
            }
        }
        if (has_unmapped) {
            m_statusText += L"  (some ending slots hold values that are not mapped - see Raw Inspector)";
        } else if (!ps.parse_errors.empty()) {
            m_statusText += L"  (parser warnings: see Raw Inspector)";
        }
    }
    m_hasTempStatus = false;
}

void AppWindow::rebuild_debug_filter() {
    m_filteredDebugIdx.clear();
    std::string q = lower_u8(wide_to_utf8(m_searchQuery));
    for (size_t i = 0; i < m_allDebugRows.size(); ++i) {
        if (q.empty() || m_allDebugRows[i].lower_key.find(q) != std::string::npos) {
            m_filteredDebugIdx.push_back(i);
        }
    }
    m_scrollY[1] = 0.0f;
}

// ============================================================================
// Direct2D Rendering
// ============================================================================

void AppWindow::fill_round_rect(const D2D1_RECT_F& r, float radius, D2D1_COLOR_F fill, D2D1_COLOR_F border, float stroke) {
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, radius, radius);
    m_brush->SetColor(fill);
    m_rt->FillRoundedRectangle(rr, m_brush.Get());
    if (stroke > 0.0f && border.a > 0.0f) {
        m_brush->SetColor(border);
        m_rt->DrawRoundedRectangle(rr, m_brush.Get(), stroke);
    }
}

void AppWindow::draw_text(const std::wstring& text, IDWriteTextFormat* fmt, const D2D1_RECT_F& r, D2D1_COLOR_F color, bool clip) {
    if (text.empty() || r.right <= r.left || r.bottom <= r.top) return;
    m_brush->SetColor(color);
    m_rt->DrawTextW(
        text.c_str(),
        static_cast<UINT32>(text.size()),
        fmt,
        r,
        m_brush.Get(),
        clip ? D2D1_DRAW_TEXT_OPTIONS_CLIP : D2D1_DRAW_TEXT_OPTIONS_NONE);
}

float AppWindow::draw_badge(float x, float y, const std::wstring& text, D2D1_COLOR_F accent) {
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    float w = 72.0f;
    if (SUCCEEDED(m_dwrite->CreateTextLayout(
            text.c_str(), static_cast<UINT32>(text.size()), m_fmtBadge.Get(), 400.0f, 24.0f, layout.GetAddressOf()))) {
        DWRITE_TEXT_METRICS tm{};
        if (SUCCEEDED(layout->GetMetrics(&tm))) {
            w = std::ceil(tm.width) + 20.0f;
        }
    }
    D2D1_RECT_F r = D2D1::RectF(x, y, x + w, y + 22.0f);
    D2D1_COLOR_F bg = accent;
    bg.a = 0.15f;
    fill_round_rect(r, 9.0f, bg, accent, 1.0f);
    draw_text(text, m_fmtBadge.Get(), r, accent, true);
    return w;
}

void AppWindow::on_paint() {
    PAINTSTRUCT ps{};
    BeginPaint(m_hwnd, &ps);
    if (ensure_render_target()) {
        m_hitBoxes.clear();
        D2D1_SIZE_F sz = m_rt->GetSize();

        m_rt->BeginDraw();
        m_rt->Clear(COL_BG);

        draw_toolbar(sz);
        float banner_bot = 52.0f;
        draw_banner(sz, 50.0f, banner_bot);
        float status_top = sz.height - 28.0f;
        draw_tabs_and_body(sz, banner_bot + 10.0f, status_top - 6.0f);
        draw_status_bar(sz);

        if (m_dropdownOpen) {
            draw_slot_dropdown_popup(sz);
        } else if (!m_activeTooltip.empty()) {
            draw_tooltip(sz);
        }

        HRESULT hr = m_rt->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            discard_render_target();
        }
    }
    EndPaint(m_hwnd, &ps);
}

void AppWindow::draw_toolbar(D2D1_SIZE_F sz) {
    float x = 14.0f;
    float y = 10.0f;
    float h = 30.0f;

    auto draw_btn = [&](int id, const wchar_t* label, float w, bool enabled = true) {
        D2D1_RECT_F r = D2D1::RectF(x, y, x + w, y + h);
        bool hot = enabled && (m_hotId == id);
        fill_round_rect(r, 5.0f, hot ? COL_BTN_HOVER : COL_BTN, hot ? COL_BTN_BDR_HOV : COL_BTN_BDR, 1.0f);
        Microsoft::WRL::ComPtr<IDWriteTextLayout> tl;
        if (SUCCEEDED(m_dwrite->CreateTextLayout(label, static_cast<UINT32>(wcslen(label)), m_fmtBody.Get(), w, h, tl.GetAddressOf()))) {
            tl->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            tl->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_brush->SetColor(enabled ? COL_TEXT : COL_DISABLED);
            m_rt->DrawTextLayout(D2D1::Point2F(x, y), tl.Get(), m_brush.Get());
        }
        if (enabled) {
            m_hitBoxes.push_back({id, r, L""});
        }
        x += w + 8.0f;
    };

    draw_btn(CID_BTN_OPEN, L"Open .sav…", 98.0f);
    draw_btn(CID_BTN_FOLDER, L"Browse Folder…", 118.0f);
    draw_btn(CID_BTN_QUICK, L"Quick-browse latest", 142.0f);
    draw_btn(CID_BTN_RELOAD, L"Reload", 72.0f, m_hasFile);

    // Auto-Watch Checkbox
    {
        float cw = 132.0f;
        D2D1_RECT_F r = D2D1::RectF(x, y, x + cw, y + h);
        bool hot = (m_hotId == CID_CHK_WATCH);
        D2D1_RECT_F box = D2D1::RectF(x + 4.0f, y + 7.0f, x + 20.0f, y + 23.0f);
        fill_round_rect(box, 3.5f, m_autoWatch ? COL_WATER : COL_CARD_ALT,
                        hot ? COL_BTN_BDR_HOV : (m_autoWatch ? COL_WATER : COL_BTN_BDR), 1.2f);
        if (m_autoWatch) {
            m_brush->SetColor(COL_BG);
            m_rt->DrawLine(D2D1::Point2F(box.left + 3.5f, box.top + 8.5f),
                           D2D1::Point2F(box.left + 7.0f, box.top + 12.0f), m_brush.Get(), 2.0f);
            m_rt->DrawLine(D2D1::Point2F(box.left + 7.0f, box.top + 12.0f),
                           D2D1::Point2F(box.left + 13.0f, box.top + 4.5f), m_brush.Get(), 2.0f);
        }
        D2D1_RECT_F tr = D2D1::RectF(x + 26.0f, y + 5.0f, x + cw, y + h);
        draw_text(L"Auto-Watch File", m_fmtBody.Get(), tr, COL_TEXT, true);
        m_hitBoxes.push_back({CID_CHK_WATCH, r, L"Automatically reload when the save file changes on disk (read-only, non-locking)."});
        x += cw + 10.0f;
    }

    // Save Slot Selector / Filename Pill (privacy-safe: displays basename only, full path in tooltip)
    float right_edge = sz.width - 14.0f;
    if (right_edge > x + 80.0f) {
        D2D1_RECT_F dr = D2D1::RectF(x, y, right_edge, y + h);
        m_dropdownBtnRect = dr;
        bool hot = (m_hotId == CID_DROPDOWN_BTN) || m_dropdownOpen;
        fill_round_rect(dr, 5.0f, COL_CARD_ALT, hot ? COL_BTN_BDR_HOV : COL_BORDER, 1.0f);

        std::wstring label = m_hasFile
                                 ? basename_w(m_currentPath)
                                 : (m_slots.empty()
                                        ? L"No file loaded — drop a .sav file here"
                                        : (L"Select save slot (" + std::to_wstring(m_slots.size()) + L" found)…"));
        D2D1_RECT_F lr = D2D1::RectF(dr.left + 10.0f, dr.top + 5.0f, dr.right - 26.0f, dr.bottom - 3.0f);
        draw_text(label, m_hasFile ? m_fmtBodyBold.Get() : m_fmtBody.Get(), lr, m_hasFile ? COL_TEXT : COL_MUTED, true);

        // Dropdown chevron
        float cx = dr.right - 15.0f;
        float cy = (dr.top + dr.bottom) * 0.5f;
        m_brush->SetColor(COL_MUTED);
        m_rt->DrawLine(D2D1::Point2F(cx - 4.5f, cy - 2.0f), D2D1::Point2F(cx, cy + 2.5f), m_brush.Get(), 1.5f);
        m_rt->DrawLine(D2D1::Point2F(cx, cy + 2.5f), D2D1::Point2F(cx + 4.5f, cy - 2.0f), m_brush.Get(), 1.5f);

        std::wstring tip = m_hasFile ? m_currentPath : L"Click to choose from discovered .sav files, or drag & drop a .sav file onto the window.";
        m_hitBoxes.push_back({CID_DROPDOWN_BTN, dr, std::move(tip)});
    }
}

void AppWindow::draw_banner(D2D1_SIZE_F sz, float top_y, float& out_bottom_y) {
    float pad = 14.0f;
    float banner_h = 186.0f;
    D2D1_RECT_F br = D2D1::RectF(pad, top_y, sz.width - pad, top_y + banner_h);

    // Gradient background matching QSS qlineargradient(#2a2e33 -> #1d2024)
    D2D1_GRADIENT_STOP stops[2] = {
        {0.0f, COL_BANNER_TOP},
        {1.0f, COL_BANNER_BOT},
    };
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> gsc;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> grad;
    if (SUCCEEDED(m_rt->CreateGradientStopCollection(stops, 2, gsc.GetAddressOf())) &&
        SUCCEEDED(m_rt->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(br.left, br.top), D2D1::Point2F(br.right, br.bottom)),
            gsc.Get(), grad.GetAddressOf()))) {
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(br, 10.0f, 10.0f);
        m_rt->FillRoundedRectangle(rr, grad.Get());
        m_brush->SetColor(COL_BANNER_BDR);
        m_rt->DrawRoundedRectangle(rr, m_brush.Get(), 1.0f);
    } else {
        fill_round_rect(br, 10.0f, COL_CARD, COL_BANNER_BDR, 1.0f);
    }

    float ix = br.left + 16.0f;
    float iy = br.top + 10.0f;
    draw_text(L"CURRENT PROJECTED ENDING", m_fmtH2.Get(), D2D1::RectF(ix, iy, br.right - 16.0f, iy + 18.0f), COL_H2, true);

    std::wstring h1_txt = L"—";
    D2D1_COLOR_F h1_col = COL_H1;
    std::wstring sub_txt = L"Load a save file to begin.";

    if (m_hasFile) {
        h1_txt = utf8_to_wide(m_score.winner) + L" Ending";
        h1_col = ending_color(m_score.winner);
        const std::string& runner = m_score.ranking[1];
        if (m_score.tie_break) {
            std::optional<PropValue> seen;
            auto sit = m_values.find("AlreadySeenEndings");
            if (sit != m_values.end() && !sit->second.is_none()) seen = sit->second;
            std::string how = seen_endings_set(seen).has_value()
                                  ? "unseen-ending preference"
                                  : "default priority Leave > Maria > In Water";
            std::string tied_str;
            for (size_t i = 0; i < m_score.tied.size(); ++i) {
                if (i) tied_str += " / ";
                tied_str += m_score.tied[i];
            }
            sub_txt = utf8_to_wide("Tie-breaker win (" + tied_str + " tied at " +
                                   std::to_string(m_score.totals[m_score.winner]) + ") via " + how +
                                   ". Gap to 2nd: 0 points.");
        } else {
            int w_pts = m_score.totals[m_score.winner];
            int r_pts = m_score.totals[runner];
            std::string s = "Leads " + runner + " by " + std::to_string(m_score.gap) +
                            " point" + (m_score.gap != 1 ? "s" : "") +
                            " (" + std::to_string(w_pts) + " vs " + std::to_string(r_pts) + ").";
            sub_txt = utf8_to_wide(s);
        }
    }

    draw_text(h1_txt, m_fmtH1.Get(), D2D1::RectF(ix, iy + 18.0f, br.right - 16.0f, iy + 54.0f), h1_col, true);
    draw_text(sub_txt, m_fmtBody.Get(), D2D1::RectF(ix, iy + 53.0f, br.right - 16.0f, iy + 74.0f), COL_MUTED, true);

    // 3 Ending Score Cards
    const auto& endings = get_endings();
    const auto& bases = get_base_points();
    float cards_top = iy + 78.0f;
    float cards_bot = br.bottom - 12.0f;
    float gap = 12.0f;
    float total_w = (br.right - 16.0f) - ix;
    float card_w = (total_w - gap * 2.0f) / 3.0f;

    for (size_t i = 0; i < endings.size(); ++i) {
        const std::string& e = endings[i];
        D2D1_COLOR_F ecol = ending_color(e);
        float cx = ix + static_cast<float>(i) * (card_w + gap);
        D2D1_RECT_F cr = D2D1::RectF(cx, cards_top, cx + card_w, cards_bot);

        bool is_win = m_hasFile && (m_score.winner == e);
        fill_round_rect(cr, 8.0f, COL_CARD, is_win ? ecol : COL_BORDER, is_win ? 2.0f : 1.0f);

        int tot = m_hasFile ? m_score.totals[e] : 0;
        int base = bases.at(e);
        int delta = tot - base;

        std::wstring title = utf8_to_wide(e);
        for (wchar_t& ch : title) ch = static_cast<wchar_t>(towupper(ch));
        draw_text(title, m_fmtH2.Get(), D2D1::RectF(cr.left + 12.0f, cr.top + 6.0f, cr.right - 12.0f, cr.top + 24.0f), COL_H2, true);

        // Big score number on left, base (+delta) on right, progress bar at bottom
        draw_text(std::to_wstring(tot), m_fmtScore.Get(),
                  D2D1::RectF(cr.left + 12.0f, cr.top + 18.0f, cr.left + 110.0f, cr.top + 70.0f), ecol, true);

        if (m_hasFile) {
            wchar_t nbuf[64];
            swprintf_s(nbuf, L"base %d  (%+d)", base, delta);
            draw_text(nbuf, m_fmtBody.Get(),
                      D2D1::RectF(cr.left + 95.0f, cr.top + 40.0f, cr.right - 12.0f, cr.top + 62.0f), COL_MUTED, true);
        }

        // Progress bar (0..20)
        D2D1_RECT_F bar = D2D1::RectF(cr.left + 12.0f, cr.bottom - 18.0f, cr.right - 12.0f, cr.bottom - 7.0f);
        fill_round_rect(bar, 4.5f, COL_BAR_TRACK, COL_BORDER, 1.0f);
        float frac = std::clamp(static_cast<float>(tot) / 20.0f, 0.0f, 1.0f);
        if (frac > 0.0f) {
            float fw = std::max(8.0f, (bar.right - bar.left - 2.0f) * frac);
            D2D1_RECT_F chunk = D2D1::RectF(bar.left + 1.0f, bar.top + 1.0f, bar.left + 1.0f + fw, bar.bottom - 1.0f);
            fill_round_rect(chunk, 3.5f, ecol, D2D1::ColorF(0, 0, 0, 0), 0.0f);
        }
    }

    out_bottom_y = br.bottom;
}

void AppWindow::draw_tabs_and_body(D2D1_SIZE_F sz, float top_y, float bottom_y) {
    float pad = 14.0f;
    float tab_h = 32.0f;

    auto draw_tab = [&](int id, int tab_idx, const wchar_t* title, float tx, float tw) {
        bool sel = (m_activeTab == tab_idx);
        bool hot = (m_hotId == id);
        D2D1_RECT_F tr = D2D1::RectF(tx, top_y, tx + tw, top_y + tab_h + 2.0f);
        fill_round_rect(tr, 6.0f, sel ? hex_color(0x2B3036) : (hot ? hex_color(0x252A2F) : hex_color(0x1F2327)), COL_BORDER, 1.0f);
        Microsoft::WRL::ComPtr<IDWriteTextLayout> tl;
        if (SUCCEEDED(m_dwrite->CreateTextLayout(title, static_cast<UINT32>(wcslen(title)),
                                                 sel ? m_fmtBodyBold.Get() : m_fmtBody.Get(), tw, tab_h, tl.GetAddressOf()))) {
            tl->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            tl->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_brush->SetColor(sel ? COL_H1 : COL_MUTED);
            m_rt->DrawTextLayout(D2D1::Point2F(tx, top_y), tl.Get(), m_brush.Get());
        }
        m_hitBoxes.push_back({id, D2D1::RectF(tx, top_y, tx + tw, top_y + tab_h), L""});
    };

    draw_tab(CID_TAB_STATS, 0, L"Statistics", pad, 130.0f);
    draw_tab(CID_TAB_DEBUG, 1, L"Raw Inspector / Debug", pad + 134.0f, 196.0f);

    D2D1_RECT_F pane = D2D1::RectF(pad, top_y + tab_h, sz.width - pad, std::max(top_y + tab_h + 40.0f, bottom_y));
    fill_round_rect(pane, 6.0f, hex_color(0x1A1D21), COL_BORDER, 1.0f);

    if (m_activeTab == 0) {
        draw_stats_tab(pane);
    } else {
        draw_debug_tab(pane);
    }
}

void AppWindow::draw_stats_tab(const D2D1_RECT_F& pane) {
    D2D1_RECT_F inner = D2D1::RectF(pane.left + 2.0f, pane.top + 2.0f, pane.right - 14.0f, pane.bottom - 2.0f);
    m_viewportH = std::max(1.0f, inner.bottom - inner.top);

    m_rt->PushAxisAlignedClip(D2D1::RectF(pane.left + 1.0f, pane.top + 1.0f, pane.right - 1.0f, pane.bottom - 1.0f),
                              D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    float x0 = inner.left + 12.0f;
    float x1 = inner.right - 6.0f;
    float avail_w = std::max(300.0f, x1 - x0);
    float y = inner.top + 10.0f - m_scrollY[0];

    // Column proportions matching ui.py (3 : 2 : 2 : 3)
    float col0_w = avail_w * 0.30f;
    float col1_w = avail_w * 0.19f;
    float col2_w = avail_w * 0.21f;

    auto draw_factor_group = [&](const char* group_key, const wchar_t* group_title) {
        draw_text(group_title, m_fmtH2.Get(), D2D1::RectF(x0, y, x1, y + 20.0f), COL_H2, true);
        y += 24.0f;

        // Count rows in group
        std::vector<size_t> idxs;
        for (size_t i = 0; i < m_score.results.size(); ++i) {
            if (m_score.results[i].factor.group == group_key) idxs.push_back(i);
        }

        float hdr_h = 28.0f;
        float row_h = 44.0f;
        float card_h = hdr_h + static_cast<float>(idxs.size()) * row_h + 6.0f;
        D2D1_RECT_F card = D2D1::RectF(x0, y, x1, y + card_h);
        fill_round_rect(card, 8.0f, COL_CARD, COL_BORDER, 1.0f);

        float cx0 = card.left + 12.0f;
        float cx1 = cx0 + col0_w;
        float cx2 = cx1 + col1_w;
        float cx3 = cx2 + col2_w;
        float cx4 = card.right - 12.0f;

        // Column headers
        float hy = card.top + 6.0f;
        draw_text(L"Factor", m_fmtBody.Get(), D2D1::RectF(cx0, hy, cx1, hy + 20.0f), COL_MUTED, true);
        draw_text(L"Value",  m_fmtBody.Get(), D2D1::RectF(cx1, hy, cx2, hy + 20.0f), COL_MUTED, true);
        draw_text(L"Impact", m_fmtBody.Get(), D2D1::RectF(cx2, hy, cx3, hy + 20.0f), COL_MUTED, true);
        draw_text(L"Rule",   m_fmtBody.Get(), D2D1::RectF(cx3, hy, cx4, hy + 20.0f), COL_MUTED, true);

        float ry = card.top + hdr_h;
        for (size_t k = 0; k < idxs.size(); ++k) {
            size_t fi = idxs[k];
            const FactorResult& fr = m_score.results[fi];
            const Factor& f = fr.factor;
            int hid = CID_FACTOR_BASE + static_cast<int>(fi);

            D2D1_RECT_F row_r = D2D1::RectF(card.left + 3.0f, ry, card.right - 3.0f, ry + row_h);
            if (m_hotId == hid) {
                fill_round_rect(row_r, 5.0f, COL_CARD_HOVER, D2D1::ColorF(0, 0, 0, 0), 0.0f);
            }
            // Subtle separator line
            m_brush->SetColor(hex_color(0x2B3036));
            m_rt->DrawLine(D2D1::Point2F(card.left + 10.0f, ry), D2D1::Point2F(card.right - 10.0f, ry), m_brush.Get(), 1.0f);

            // Only invoke DirectWrite text layout if row intersects viewport
            if (row_r.bottom >= pane.top && row_r.top <= pane.bottom) {
                draw_text(utf8_to_wide(f.name), m_fmtBodyBold.Get(),
                          D2D1::RectF(cx0, ry + 4.0f, cx1 - 8.0f, ry + 23.0f), COL_TEXT, true);
                draw_text(utf8_to_wide(f.prop), m_fmtSmall.Get(),
                          D2D1::RectF(cx0, ry + 23.0f, cx1 - 8.0f, ry + 41.0f), COL_MUTED, true);

                std::string val_str = fr.display_value;
                if (fr.present && f.kind == "number" && f.target.has_value() && *f.target > 0.0) {
                    if (auto n = as_number(fr.raw)) {
                        int pct = static_cast<int>(std::clamp(*n / *f.target * 100.0, 0.0, 100.0));
                        val_str += "  (" + std::to_string(pct) + "%)";
                    }
                }
                draw_text(utf8_to_wide(val_str), m_fmtBodyBold.Get(),
                          D2D1::RectF(cx1, ry + 11.0f, cx2 - 8.0f, ry + 34.0f),
                          fr.present ? COL_TEXT : COL_MUTED, true);

                // Impact badges matching badge_text() in ui.py
                float bx = cx2;
                float by = ry + 11.0f;
                bool drew_any = false;
                if (fr.present) {
                    for (const auto& e : get_endings()) {
                        auto dit = fr.deltas.find(e);
                        int d = (dit != fr.deltas.end()) ? dit->second : 0;
                        if (d != 0) {
                            char bbuf[48];
                            std::snprintf(bbuf, sizeof(bbuf), "%s %+d", e.c_str(), d);
                            D2D1_COLOR_F bcol = (d < 0) ? COL_PENALTY : ending_color(e);
                            bx += draw_badge(bx, by, utf8_to_wide(bbuf), bcol) + 6.0f;
                            drew_any = true;
                        }
                    }
                }
                if (!drew_any) {
                    draw_badge(bx, by, L"Neutral", COL_NEUTRAL);
                }

                draw_text(utf8_to_wide(f.threshold_text), m_fmtSmall.Get(),
                          D2D1::RectF(cx3, ry + 6.0f, cx4, ry + 40.0f), COL_MUTED, true);
            }

            // Register tooltip hitbox clipped to visible pane
            if (row_r.bottom > pane.top && row_r.top < pane.bottom) {
                D2D1_RECT_F vis_r = D2D1::RectF(
                    row_r.left,
                    std::max(row_r.top, pane.top),
                    row_r.right,
                    std::min(row_r.bottom, pane.bottom));
                std::wstring tip = utf8_to_wide(f.description + "\n\nRule: " + f.threshold_text);
                m_hitBoxes.push_back({hid, vis_r, std::move(tip)});
            }
            ry += row_h;
        }
        y += card_h + 16.0f;
    };

    draw_factor_group("counter", L"PLAYTHROUGH COUNTERS (LIVE PROGRESS)");
    draw_factor_group("story", L"STORY & PUZZLE DECISIONS");

    // Informational & NG+ / Secret Endings card
    draw_text(L"INFORMATIONAL & NG+ / SECRET ENDINGS (NO POINT IMPACT)", m_fmtH2.Get(),
              D2D1::RectF(x0, y, x1, y + 20.0f), COL_H2, true);
    y += 24.0f;

    std::vector<std::pair<std::wstring, std::wstring>> info_rows;
    for (const auto& ip : get_info_props()) {
        info_rows.emplace_back(utf8_to_wide(ip), format_info_value(m_values, ip));
    }
    if (m_parsed.has_value() && !m_parsed->extras.empty()) {
        const auto& ex = m_parsed->extras;
        bool any_main_seen = (ex.contains("EndingLeave") && ex.at("EndingLeave") > 0) ||
                             (ex.contains("EndingMaria") && ex.at("EndingMaria") > 0) ||
                             (ex.contains("EndingInWater") && ex.at("EndingInWater") > 0);
        bool water_seen = ex.contains("EndingInWater") && ex.at("EndingInWater") > 0;
        info_rows.emplace_back(
            L"NG+ Secret Endings Eligibility",
            any_main_seen
                ? (water_seen
                       ? L"NG+ Unlocked — Rebirth, Dog, UFO, Bliss, and Stillness (In Water seen) eligible on NG+"
                       : L"NG+ Unlocked — Rebirth, Dog, UFO, and Bliss eligible on NG+ (Stillness requires In Water)")
                : L"First Playthrough (complete Leave / Maria / In Water once to unlock NG+ endings)");

        std::string extra_seen;
        if (ex.contains("EndingRebirth") && ex.at("EndingRebirth") > 0) extra_seen += "Rebirth, ";
        if (ex.contains("EndingDog") && ex.at("EndingDog") > 0) extra_seen += "Dog, ";
        if (ex.contains("EndingUFO") && ex.at("EndingUFO") > 0) extra_seen += "UFO, ";
        if (!extra_seen.empty()) extra_seen.resize(extra_seen.size() - 2);
        info_rows.emplace_back(
            L"Seen NG+ Endings (UcaSave)",
            extra_seen.empty() ? L"(none seen yet)" : utf8_to_wide(extra_seen));
    }

    float info_row_h = 30.0f;
    float info_h = static_cast<float>(info_rows.size()) * info_row_h + 14.0f;
    D2D1_RECT_F icard = D2D1::RectF(x0, y, x1, y + info_h);
    fill_round_rect(icard, 8.0f, COL_CARD, COL_BORDER, 1.0f);
    float iy = icard.top + 7.0f;
    for (const auto& [k, v] : info_rows) {
        draw_text(k, m_fmtBodyBold.Get(), D2D1::RectF(icard.left + 12.0f, iy + 4.0f, icard.left + col0_w + 12.0f, iy + 26.0f), COL_TEXT, true);
        draw_text(v, m_fmtBody.Get(), D2D1::RectF(icard.left + col0_w + 20.0f, iy + 4.0f, icard.right - 12.0f, iy + 26.0f), COL_MUTED, true);
        iy += info_row_h;
    }
    y += info_h + 14.0f;

    m_contentH[0] = (y + m_scrollY[0]) - inner.top;
    m_rt->PopAxisAlignedClip();

    // Draw scrollbar on right edge of pane
    m_scrollTrackRect = D2D1::RectF(pane.right - 11.0f, pane.top + 6.0f, pane.right - 4.0f, pane.bottom - 6.0f);
    if (m_contentH[0] > m_viewportH) {
        fill_round_rect(m_scrollTrackRect, 3.5f, COL_BAR_TRACK, D2D1::ColorF(0, 0, 0, 0), 0.0f);
        float track_h = m_scrollTrackRect.bottom - m_scrollTrackRect.top;
        float thumb_h = std::max(28.0f, track_h * (m_viewportH / m_contentH[0]));
        float max_sc = m_contentH[0] - m_viewportH;
        float t = std::clamp(m_scrollY[0] / max_sc, 0.0f, 1.0f);
        float ty = m_scrollTrackRect.top + t * (track_h - thumb_h);
        m_scrollThumbRect = D2D1::RectF(m_scrollTrackRect.left, ty, m_scrollTrackRect.right, ty + thumb_h);
        fill_round_rect(m_scrollThumbRect, 3.5f, m_draggingScroll ? COL_H2 : COL_BTN_BDR_HOV, D2D1::ColorF(0, 0, 0, 0), 0.0f);
    } else {
        m_scrollThumbRect = {};
    }
}

void AppWindow::draw_debug_tab(const D2D1_RECT_F& pane) {
    float x0 = pane.left + 12.0f;
    float x1 = pane.right - 18.0f;

    // Search bar pinned at top of Debug tab
    float sy = pane.top + 10.0f;
    m_searchBoxRect = D2D1::RectF(x0, sy, x1 - 150.0f, sy + 30.0f);
    fill_round_rect(m_searchBoxRect, 5.0f, COL_CARD_ALT, m_searchFocused ? COL_LEAVE : COL_BORDER, m_searchFocused ? 1.5f : 1.0f);
    m_hitBoxes.push_back({CID_SEARCH_BOX, m_searchBoxRect, L"Click and type to filter all parsed GVAS properties and strings."});

    if (m_searchQuery.empty()) {
        draw_text(
            m_searchFocused ? L"|" : L"Filter all strings / properties in the save (e.g. Coin, Egg, Ending)…",
            m_fmtBody.Get(),
            D2D1::RectF(m_searchBoxRect.left + 10.0f, sy + 5.0f, m_searchBoxRect.right - 10.0f, sy + 27.0f),
            m_searchFocused ? COL_LEAVE : COL_MUTED, true);
    } else {
        std::wstring disp = m_searchQuery + (m_searchFocused ? L"|" : L"");
        draw_text(disp, m_fmtBody.Get(),
                  D2D1::RectF(m_searchBoxRect.left + 10.0f, sy + 5.0f, m_searchBoxRect.right - 34.0f, sy + 27.0f),
                  COL_TEXT, true);
        D2D1_RECT_F clr = D2D1::RectF(m_searchBoxRect.right - 28.0f, sy + 4.0f, m_searchBoxRect.right - 6.0f, sy + 26.0f);
        fill_round_rect(clr, 4.0f, (m_hotId == CID_SEARCH_CLEAR) ? COL_BTN_HOVER : COL_BTN, COL_BTN_BDR, 1.0f);
        draw_text(L"×", m_fmtBodyBold.Get(), D2D1::RectF(clr.left + 6.0f, clr.top + 1.0f, clr.right, clr.bottom), COL_TEXT, true);
        m_hitBoxes.push_back({CID_SEARCH_CLEAR, clr, L"Clear search filter (Esc)"});
    }

    size_t total_matches = m_filteredDebugIdx.size();
    size_t shown_matches = std::min<size_t>(total_matches, 3000);
    std::wstring cnt_txt = std::to_wstring(total_matches) + L" matches" + (total_matches > 3000 ? L" (3000 shown)" : L"");
    draw_text(cnt_txt, m_fmtSmall.Get(), D2D1::RectF(m_searchBoxRect.right + 10.0f, sy + 7.0f, x1 + 6.0f, sy + 27.0f), COL_MUTED, true);

    D2D1_RECT_F clip_r = D2D1::RectF(pane.left + 2.0f, sy + 38.0f, pane.right - 14.0f, pane.bottom - 4.0f);
    m_viewportH = std::max(1.0f, clip_r.bottom - clip_r.top);
    m_rt->PushAxisAlignedClip(clip_r, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    float y = clip_r.top + 4.0f - m_scrollY[1];

    // 1. GVAS Header / Parse Diagnostics
    draw_text(L"GVAS HEADER / PARSE DIAGNOSTICS", m_fmtH2.Get(), D2D1::RectF(x0, y, x1, y + 18.0f), COL_H2, true);
    y += 22.0f;
    std::wstring diag = m_hasFile ? m_debugDiagText : L"No save loaded.";
    int diag_lines = 1 + static_cast<int>(std::count(diag.begin(), diag.end(), L'\n'));
    float diag_h = std::max(60.0f, static_cast<float>(diag_lines) * 16.5f + 16.0f);
    D2D1_RECT_F dcard = D2D1::RectF(x0, y, x1, y + diag_h);
    fill_round_rect(dcard, 6.0f, COL_CARD_ALT, COL_BORDER, 1.0f);
    if (dcard.bottom >= clip_r.top && dcard.top <= clip_r.bottom) {
        Microsoft::WRL::ComPtr<IDWriteTextFormat> monoWrap;
        m_dwrite->CreateTextFormat(L"Consolas", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                   DWRITE_FONT_STRETCH_NORMAL, 9.0f * (96.0f / 72.0f), L"en-us", monoWrap.GetAddressOf());
        if (monoWrap) {
            draw_text(diag, monoWrap.Get(), D2D1::RectF(dcard.left + 10.0f, dcard.top + 8.0f, dcard.right - 10.0f, dcard.bottom - 8.0f), COL_TEXT, true);
        }
    }
    y += diag_h + 14.0f;

    // 2. Matched Ending-Related Keys (Fallback Scanner)
    size_t n_hits = m_parsed.has_value() ? m_parsed->hits.size() : 0;
    draw_text(L"MATCHED ENDING-RELATED KEYS (FALLBACK SCANNER)", m_fmtH2.Get(), D2D1::RectF(x0, y, x1, y + 18.0f), COL_H2, true);
    y += 22.0f;
    float hit_row_h = 22.0f;
    float hits_h = 26.0f + static_cast<float>(std::max<size_t>(1, n_hits)) * hit_row_h + 6.0f;
    D2D1_RECT_F hcard = D2D1::RectF(x0, y, x1, y + hits_h);
    fill_round_rect(hcard, 6.0f, COL_CARD_ALT, COL_BORDER, 1.0f);
    float w_avail = x1 - x0 - 20.0f;
    float hc0 = hcard.left + 10.0f;
    float hc1 = hc0 + w_avail * 0.24f;
    float hc2 = hc1 + 80.0f;
    float hc3 = hc2 + 56.0f;
    float hc4 = hc3 + 130.0f;
    float hc5 = hcard.right - 10.0f;
    draw_text(L"Key", hc0 < hc1 ? m_fmtSmall.Get() : m_fmtSmall.Get(), D2D1::RectF(hc0, y + 5.0f, hc1, y + 23.0f), COL_MUTED, true);
    draw_text(L"Offset", m_fmtSmall.Get(), D2D1::RectF(hc1, y + 5.0f, hc2, y + 23.0f), COL_MUTED, true);
    draw_text(L"Enc", m_fmtSmall.Get(), D2D1::RectF(hc2, y + 5.0f, hc3, y + 23.0f), COL_MUTED, true);
    draw_text(L"Type", m_fmtSmall.Get(), D2D1::RectF(hc3, y + 5.0f, hc4, y + 23.0f), COL_MUTED, true);
    draw_text(L"Decoded Value / Hex", m_fmtSmall.Get(), D2D1::RectF(hc4, y + 5.0f, hc5, y + 23.0f), COL_MUTED, true);

    if (n_hits == 0) {
        draw_text(L"(no hits)", m_fmtMono.Get(), D2D1::RectF(hc0, y + 26.0f, hc5, y + 46.0f), COL_MUTED, true);
    } else {
        char obuf[32];
        for (size_t i = 0; i < n_hits; ++i) {
            float ry = y + 26.0f + static_cast<float>(i) * hit_row_h;
            if (ry + hit_row_h < clip_r.top || ry > clip_r.bottom) continue;
            const ScanHit& h = m_parsed->hits[i];
            std::snprintf(obuf, sizeof(obuf), "0x%zX", h.offset);
            std::string dtype = h.decoded.has_value() ? h.decoded->type : "?";
            std::string dval = h.decoded.has_value() ? repr_value(simplify(h.decoded->value)) : ("(raw) " + h.hex_context);
            draw_text(utf8_to_wide(h.key), m_fmtMono.Get(), D2D1::RectF(hc0, ry + 2.0f, hc1 - 6.0f, ry + hit_row_h), COL_TEXT, true);
            draw_text(utf8_to_wide(obuf), m_fmtMono.Get(), D2D1::RectF(hc1, ry + 2.0f, hc2 - 6.0f, ry + hit_row_h), COL_MUTED, true);
            draw_text(utf8_to_wide(h.encoding), m_fmtMono.Get(), D2D1::RectF(hc2, ry + 2.0f, hc3 - 6.0f, ry + hit_row_h), COL_MUTED, true);
            draw_text(utf8_to_wide(dtype), m_fmtMono.Get(), D2D1::RectF(hc3, ry + 2.0f, hc4 - 6.0f, ry + hit_row_h), COL_LEAVE, true);
            draw_text(utf8_to_wide(dval), m_fmtMono.Get(), D2D1::RectF(hc4, ry + 2.0f, hc5, ry + hit_row_h), COL_TEXT, true);
        }
    }
    y += hits_h + 14.0f;

    // 3. All Strings & Properties (virtualized table)
    draw_text(L"ALL STRINGS & PROPERTIES", m_fmtH2.Get(), D2D1::RectF(x0, y, x1, y + 18.0f), COL_H2, true);
    y += 22.0f;
    float s_row_h = 21.0f;
    float scard_h = 26.0f + static_cast<float>(std::max<size_t>(1, shown_matches)) * s_row_h + 6.0f;
    D2D1_RECT_F scard = D2D1::RectF(x0, y, x1, y + scard_h);
    fill_round_rect(scard, 6.0f, COL_CARD_ALT, COL_BORDER, 1.0f);

    float sc0 = scard.left + 10.0f;
    float sc1 = sc0 + 74.0f;
    float sc2 = sc1 + 84.0f;
    float sc3 = sc2 + 124.0f;
    float sc4 = scard.right - 10.0f;
    draw_text(L"Source", m_fmtSmall.Get(), D2D1::RectF(sc0, y + 5.0f, sc1, y + 23.0f), COL_MUTED, true);
    draw_text(L"Offset", m_fmtSmall.Get(), D2D1::RectF(sc1, y + 5.0f, sc2, y + 23.0f), COL_MUTED, true);
    draw_text(L"Type", m_fmtSmall.Get(), D2D1::RectF(sc2, y + 5.0f, sc3, y + 23.0f), COL_MUTED, true);
    draw_text(L"Text / Value", m_fmtSmall.Get(), D2D1::RectF(sc3, y + 5.0f, sc4, y + 23.0f), COL_MUTED, true);

    if (shown_matches == 0) {
        draw_text(L"(no matching rows)", m_fmtMono.Get(), D2D1::RectF(sc0, y + 26.0f, sc4, y + 46.0f), COL_MUTED, true);
    } else {
        float table_top = y + 26.0f;
        size_t first_vis = 0;
        if (clip_r.top > table_top) {
            first_vis = static_cast<size_t>((clip_r.top - table_top) / s_row_h);
        }
        for (size_t i = first_vis; i < shown_matches; ++i) {
            float ry = table_top + static_cast<float>(i) * s_row_h;
            if (ry > clip_r.bottom) break;
            const DebugRow& dr = m_allDebugRows[m_filteredDebugIdx[i]];
            draw_text(dr.source, m_fmtMono.Get(), D2D1::RectF(sc0, ry + 2.0f, sc1 - 4.0f, ry + s_row_h),
                      dr.source == L"property" ? COL_WATER : COL_MUTED, true);
            draw_text(dr.offset, m_fmtMono.Get(), D2D1::RectF(sc1, ry + 2.0f, sc2 - 4.0f, ry + s_row_h), COL_MUTED, true);
            draw_text(dr.type, m_fmtMono.Get(), D2D1::RectF(sc2, ry + 2.0f, sc3 - 4.0f, ry + s_row_h), COL_LEAVE, true);
            draw_text(dr.text, m_fmtMono.Get(), D2D1::RectF(sc3, ry + 2.0f, sc4, ry + s_row_h), COL_TEXT, true);
        }
    }
    y += scard_h + 14.0f;

    m_contentH[1] = (y + m_scrollY[1]) - clip_r.top;
    m_rt->PopAxisAlignedClip();

    // Scrollbar
    m_scrollTrackRect = D2D1::RectF(pane.right - 11.0f, clip_r.top + 4.0f, pane.right - 4.0f, pane.bottom - 6.0f);
    if (m_contentH[1] > m_viewportH) {
        fill_round_rect(m_scrollTrackRect, 3.5f, COL_BAR_TRACK, D2D1::ColorF(0, 0, 0, 0), 0.0f);
        float track_h = m_scrollTrackRect.bottom - m_scrollTrackRect.top;
        float thumb_h = std::max(28.0f, track_h * (m_viewportH / m_contentH[1]));
        float max_sc = m_contentH[1] - m_viewportH;
        float t = std::clamp(m_scrollY[1] / max_sc, 0.0f, 1.0f);
        float ty = m_scrollTrackRect.top + t * (track_h - thumb_h);
        m_scrollThumbRect = D2D1::RectF(m_scrollTrackRect.left, ty, m_scrollTrackRect.right, ty + thumb_h);
        fill_round_rect(m_scrollThumbRect, 3.5f, m_draggingScroll ? COL_H2 : COL_BTN_BDR_HOV, D2D1::ColorF(0, 0, 0, 0), 0.0f);
    } else {
        m_scrollThumbRect = {};
    }
}

void AppWindow::draw_status_bar(D2D1_SIZE_F sz) {
    D2D1_RECT_F sr = D2D1::RectF(0.0f, sz.height - 26.0f, sz.width, sz.height);
    m_brush->SetColor(hex_color(0x141619));
    m_rt->FillRectangle(sr, m_brush.Get());
    m_brush->SetColor(COL_BORDER);
    m_rt->DrawLine(D2D1::Point2F(0.0f, sr.top), D2D1::Point2F(sz.width, sr.top), m_brush.Get(), 1.0f);

    const std::wstring& msg = m_hasTempStatus ? m_tempStatusText : m_statusText;
    draw_text(msg, m_fmtSmall.Get(), D2D1::RectF(14.0f, sr.top + 5.0f, sz.width - 14.0f, sr.bottom - 2.0f),
              m_hasTempStatus ? COL_WATER : COL_MUTED, true);
}

void AppWindow::draw_slot_dropdown_popup(D2D1_SIZE_F sz) {
    float item_h = 28.0f;
    size_t count = std::max<size_t>(1, m_slots.size());
    float max_h = std::min(320.0f, sz.height - m_dropdownBtnRect.bottom - 20.0f);
    float pop_h = std::min(max_h, static_cast<float>(count) * item_h + 8.0f);
    float left = std::min(m_dropdownBtnRect.left, sz.width - 260.0f);
    m_dropdownPopupRect = D2D1::RectF(left, m_dropdownBtnRect.bottom + 4.0f, m_dropdownBtnRect.right, m_dropdownBtnRect.bottom + 4.0f + pop_h);

    fill_round_rect(m_dropdownPopupRect, 6.0f, hex_color(0x23282D), COL_BTN_BDR_HOV, 1.2f);
    D2D1_RECT_F clip = D2D1::RectF(m_dropdownPopupRect.left + 2.0f, m_dropdownPopupRect.top + 4.0f,
                                   m_dropdownPopupRect.right - 2.0f, m_dropdownPopupRect.bottom - 4.0f);
    m_rt->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    if (m_slots.empty()) {
        draw_text(L"No .sav files discovered yet — use Open .sav… or Browse Folder…",
                  m_fmtSmall.Get(),
                  D2D1::RectF(clip.left + 10.0f, clip.top + 5.0f, clip.right - 10.0f, clip.top + 25.0f),
                  COL_MUTED, true);
    } else {
        float y = clip.top - m_dropdownScroll;
        for (size_t i = 0; i < m_slots.size(); ++i) {
            D2D1_RECT_F ir = D2D1::RectF(clip.left + 2.0f, y, clip.right - 2.0f, y + item_h);
            int id = CID_SLOT_ITEM_BASE + static_cast<int>(i);
            bool active = (m_slots[i].full_path == m_currentPath);
            bool hot = (m_hotId == id);
            if (hot || active) {
                fill_round_rect(ir, 4.0f, hot ? hex_color(0x35495E) : hex_color(0x2B3640), D2D1::ColorF(0, 0, 0, 0), 0.0f);
            }
            if (ir.bottom > clip.top && ir.top < clip.bottom) {
                std::wstring kb = std::to_wstring((m_slots[i].file_size + 512) / 1024) + L" KB";
                draw_text(m_slots[i].filename, active ? m_fmtBodyBold.Get() : m_fmtBody.Get(),
                          D2D1::RectF(ir.left + 8.0f, ir.top + 4.0f, ir.right - 74.0f, ir.bottom - 2.0f),
                          active ? COL_WATER : COL_TEXT, true);
                draw_text(kb, m_fmtSmall.Get(),
                          D2D1::RectF(ir.right - 70.0f, ir.top + 6.0f, ir.right - 6.0f, ir.bottom - 2.0f),
                          COL_MUTED, true);
                D2D1_RECT_F vis = D2D1::RectF(ir.left, std::max(ir.top, clip.top), ir.right, std::min(ir.bottom, clip.bottom));
                m_hitBoxes.push_back({id, vis, m_slots[i].full_path});
            }
            y += item_h;
        }
    }
    m_rt->PopAxisAlignedClip();
}

void AppWindow::draw_tooltip(D2D1_SIZE_F sz) {
    float max_w = 380.0f;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> tl;
    if (FAILED(m_dwrite->CreateTextLayout(
            m_activeTooltip.c_str(), static_cast<UINT32>(m_activeTooltip.size()),
            m_fmtSmall.Get(), max_w, 400.0f, tl.GetAddressOf()))) {
        return;
    }
    DWRITE_TEXT_METRICS tm{};
    if (FAILED(tl->GetMetrics(&tm))) return;
    float tw = std::ceil(tm.width) + 18.0f;
    float th = std::ceil(tm.height) + 14.0f;

    float tx = m_mouseX + 14.0f;
    float ty = m_mouseY + 18.0f;
    if (tx + tw > sz.width - 8.0f) tx = std::max(8.0f, sz.width - tw - 8.0f);
    if (ty + th > sz.height - 8.0f) ty = std::max(8.0f, m_mouseY - th - 10.0f);

    D2D1_RECT_F tr = D2D1::RectF(tx, ty, tx + tw, ty + th);
    fill_round_rect(tr, 5.0f, hex_color(0x2B3036, 0.97f), hex_color(0x5E666E), 1.0f);
    m_brush->SetColor(COL_H1);
    m_rt->DrawTextLayout(D2D1::Point2F(tx + 9.0f, ty + 7.0f), tl.Get(), m_brush.Get());
}

// ============================================================================
// Input & Win32 Message Handling
// ============================================================================

void AppWindow::clamp_scroll() {
    float max_sc = std::max(0.0f, m_contentH[m_activeTab] - m_viewportH);
    m_scrollY[m_activeTab] = std::clamp(m_scrollY[m_activeTab], 0.0f, max_sc);
}

void AppWindow::on_mouse_move(float x, float y) {
    m_mouseX = x;
    m_mouseY = y;

    if (m_draggingScroll) {
        float track_h = m_scrollTrackRect.bottom - m_scrollTrackRect.top;
        float thumb_h = m_scrollThumbRect.bottom - m_scrollThumbRect.top;
        float travel = std::max(1.0f, track_h - thumb_h);
        float max_sc = std::max(0.0f, m_contentH[m_activeTab] - m_viewportH);
        float dy = y - m_dragStartY;
        m_scrollY[m_activeTab] = std::clamp(m_dragStartScroll + (dy / travel) * max_sc, 0.0f, max_sc);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    int new_hot = CID_NONE;
    std::wstring new_tip;
    // Iterate reverse so popup overlays win hit-test priority over underlying content
    for (auto it = m_hitBoxes.rbegin(); it != m_hitBoxes.rend(); ++it) {
        if (pt_in_rect(x, y, it->rect)) {
            new_hot = it->id;
            new_tip = it->tooltip;
            break;
        }
    }
    if (new_hot != m_hotId || new_tip != m_activeTooltip) {
        m_hotId = new_hot;
        m_activeTooltip = std::move(new_tip);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    } else if (!m_activeTooltip.empty()) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void AppWindow::on_lbutton_down(float x, float y) {
    if (m_dropdownOpen) {
        if (pt_in_rect(x, y, m_dropdownPopupRect)) {
            for (auto it = m_hitBoxes.rbegin(); it != m_hitBoxes.rend(); ++it) {
                if (it->id >= CID_SLOT_ITEM_BASE && pt_in_rect(x, y, it->rect)) {
                    size_t idx = static_cast<size_t>(it->id - CID_SLOT_ITEM_BASE);
                    m_dropdownOpen = false;
                    if (idx < m_slots.size()) {
                        load_save_file(m_slots[idx].full_path, false);
                    }
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                    return;
                }
            }
            return;
        }
        bool clicked_toggle = pt_in_rect(x, y, m_dropdownBtnRect);
        m_dropdownOpen = false;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        if (clicked_toggle) return;
    }

    // Check scrollbar thumb / track
    if (m_contentH[m_activeTab] > m_viewportH && pt_in_rect(x, y, m_scrollTrackRect)) {
        if (pt_in_rect(x, y, m_scrollThumbRect)) {
            m_draggingScroll = true;
            m_dragStartY = y;
            m_dragStartScroll = m_scrollY[m_activeTab];
            SetCapture(m_hwnd);
        } else {
            float track_h = m_scrollTrackRect.bottom - m_scrollTrackRect.top;
            float t = std::clamp((y - m_scrollTrackRect.top) / std::max(1.0f, track_h), 0.0f, 1.0f);
            m_scrollY[m_activeTab] = t * (m_contentH[m_activeTab] - m_viewportH);
            clamp_scroll();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }

    int hit = CID_NONE;
    for (auto it = m_hitBoxes.rbegin(); it != m_hitBoxes.rend(); ++it) {
        if (pt_in_rect(x, y, it->rect)) {
            hit = it->id;
            break;
        }
    }

    bool prev_focus = m_searchFocused;
    m_searchFocused = (hit == CID_SEARCH_BOX);
    if (prev_focus != m_searchFocused) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    switch (hit) {
    case CID_BTN_OPEN:
        open_file_dialog();
        break;
    case CID_BTN_FOLDER:
        browse_folder_dialog();
        break;
    case CID_BTN_QUICK:
        quick_browse_latest();
        break;
    case CID_BTN_RELOAD:
        if (m_hasFile) load_save_file(m_currentPath, false);
        break;
    case CID_CHK_WATCH:
        m_autoWatch = !m_autoWatch;
        if (m_autoWatch) SetTimer(m_hwnd, TIMER_POLL, 1500, nullptr);
        else {
            KillTimer(m_hwnd, TIMER_POLL);
            KillTimer(m_hwnd, TIMER_DEBOUNCE);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        break;
    case CID_DROPDOWN_BTN:
        m_dropdownOpen = !m_dropdownOpen;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        break;
    case CID_TAB_STATS:
        m_activeTab = 0;
        m_searchFocused = false;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        break;
    case CID_TAB_DEBUG:
        m_activeTab = 1;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        break;
    case CID_SEARCH_CLEAR:
        m_searchQuery.clear();
        m_searchFocused = true;
        rebuild_debug_filter();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        break;
    default:
        break;
    }
}

void AppWindow::on_lbutton_up(float /*x*/, float /*y*/) {
    if (m_draggingScroll) {
        m_draggingScroll = false;
        ReleaseCapture();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void AppWindow::on_mouse_wheel(short delta, float x, float y) {
    float step = -static_cast<float>(delta) / 120.0f * 56.0f;
    if (m_dropdownOpen && pt_in_rect(x, y, m_dropdownPopupRect)) {
        float total_h = static_cast<float>(m_slots.size()) * 28.0f;
        float vis_h = (m_dropdownPopupRect.bottom - m_dropdownPopupRect.top) - 8.0f;
        m_dropdownScroll = std::clamp(m_dropdownScroll + step, 0.0f, std::max(0.0f, total_h - vis_h));
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    m_scrollY[m_activeTab] += step;
    clamp_scroll();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void AppWindow::on_char(wchar_t ch) {
    if (!m_searchFocused || m_activeTab != 1) return;
    if (ch == L'\b') {
        if (!m_searchQuery.empty()) {
            m_searchQuery.pop_back();
            rebuild_debug_filter();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    } else if (ch >= 32 && ch != 127) {
        m_searchQuery.push_back(ch);
        rebuild_debug_filter();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void AppWindow::on_keydown(WPARAM vk) {
    if (vk == VK_ESCAPE) {
        if (m_dropdownOpen) {
            m_dropdownOpen = false;
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (m_searchFocused && !m_searchQuery.empty()) {
            m_searchQuery.clear();
            rebuild_debug_filter();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
    }
    if (vk == VK_F5 && m_hasFile) {
        load_save_file(m_currentPath, false);
        return;
    }
    if (m_searchFocused && m_activeTab == 1 && (GetKeyState(VK_CONTROL) & 0x8000) && vk == 'V') {
        if (OpenClipboard(m_hwnd)) {
            HANDLE hData = GetClipboardData(CF_UNICODETEXT);
            if (hData) {
                const wchar_t* psz = static_cast<const wchar_t*>(GlobalLock(hData));
                if (psz) {
                    for (const wchar_t* p = psz; *p; ++p) {
                        if (*p >= 32 && *p != 127) m_searchQuery.push_back(*p);
                    }
                    GlobalUnlock(hData);
                    rebuild_debug_filter();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }
            CloseClipboard();
        }
        return;
    }
    if (!m_searchFocused) {
        if (vk == VK_PRIOR) {
            m_scrollY[m_activeTab] -= m_viewportH * 0.85f;
            clamp_scroll();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        } else if (vk == VK_NEXT) {
            m_scrollY[m_activeTab] += m_viewportH * 0.85f;
            clamp_scroll();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        } else if (vk == VK_HOME) {
            m_scrollY[m_activeTab] = 0.0f;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        } else if (vk == VK_END) {
            m_scrollY[m_activeTab] = std::max(0.0f, m_contentH[m_activeTab] - m_viewportH);
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }
}

LRESULT CALLBACK AppWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<AppWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    } else {
        self = reinterpret_cast<AppWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->handle_message(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT AppWindow::handle_message(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1; // Prevent GDI background flash

    case WM_PAINT:
        on_paint();
        return 0;

    case WM_SIZE:
        if (m_rt) {
            UINT w = std::max<UINT>(1, LOWORD(lParam));
            UINT h = std::max<UINT>(1, HIWORD(lParam));
            m_rt->Resize(D2D1::SizeU(w, h));
            clamp_scroll();
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;

    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        mmi->ptMinTrackSize.x = MulDiv(780, static_cast<int>(m_dpi), 96);
        mmi->ptMinTrackSize.y = MulDiv(560, static_cast<int>(m_dpi), 96);
        return 0;
    }

    case WM_DPICHANGED: {
        UINT new_dpi = HIWORD(wParam);
        update_dpi(new_dpi);
        const RECT* prc = reinterpret_cast<const RECT*>(lParam);
        if (prc) {
            SetWindowPos(
                m_hwnd, nullptr,
                prc->left, prc->top,
                prc->right - prc->left,
                prc->bottom - prc->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    }

    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
        TrackMouseEvent(&tme);
        on_mouse_move(px_to_dip(GET_X_LPARAM(lParam)), px_to_dip(GET_Y_LPARAM(lParam)));
        return 0;
    }

    case WM_MOUSELEAVE:
        m_hotId = CID_NONE;
        m_activeTooltip.clear();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;

    case WM_LBUTTONDOWN:
        on_lbutton_down(px_to_dip(GET_X_LPARAM(lParam)), px_to_dip(GET_Y_LPARAM(lParam)));
        return 0;

    case WM_LBUTTONUP:
        on_lbutton_up(px_to_dip(GET_X_LPARAM(lParam)), px_to_dip(GET_Y_LPARAM(lParam)));
        return 0;

    case WM_MOUSEWHEEL: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(m_hwnd, &pt);
        on_mouse_wheel(GET_WHEEL_DELTA_WPARAM(wParam), px_to_dip(pt.x), px_to_dip(pt.y));
        return 0;
    }

    case WM_CHAR:
        on_char(static_cast<wchar_t>(wParam));
        return 0;

    case WM_KEYDOWN:
        on_keydown(wParam);
        return 0;

    case WM_DROPFILES: {
        HDROP hDrop = reinterpret_cast<HDROP>(wParam);
        wchar_t file_buf[MAX_PATH * 4]{};
        if (DragQueryFileW(hDrop, 0, file_buf, static_cast<UINT>(std::size(file_buf))) > 0) {
            load_save_file(file_buf, false);
        }
        DragFinish(hDrop);
        return 0;
    }

    case WM_TIMER:
        if (wParam == TIMER_POLL) {
            poll_watched_file();
        } else if (wParam == TIMER_DEBOUNCE) {
            KillTimer(m_hwnd, TIMER_DEBOUNCE);
            if (m_hasFile) {
                load_save_file(m_currentPath, true);
            }
        } else if (wParam == TIMER_TEMP_STATUS) {
            KillTimer(m_hwnd, TIMER_TEMP_STATUS);
            m_hasTempStatus = false;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_DESTROY:
        KillTimer(m_hwnd, TIMER_POLL);
        KillTimer(m_hwnd, TIMER_DEBOUNCE);
        KillTimer(m_hwnd, TIMER_TEMP_STATUS);
        discard_render_target();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

} // namespace sh2
