#pragma once
// Pure Win32 + Direct2D + DirectWrite + DWM dark-themed GUI for SH2 Remake Ending Tracker.
// Zero third-party dependencies.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include "parser.hpp"
#include "scoring.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace sh2 {

struct SaveSlotEntry {
    std::wstring full_path;
    std::wstring filename;
    uint64_t mtime_ticks = 0;
    uint64_t file_size = 0;
    bool is_slot_save = false;
};

struct DebugRow {
    std::wstring source;
    std::wstring offset;
    std::wstring type;
    std::wstring text;
    std::string lower_key;
};

class AppWindow {
public:
    AppWindow();
    ~AppWindow();

    bool create(HINSTANCE hInstance, int nCmdShow, const std::wstring& initial_file = L"");
    int message_loop();
    HWND hwnd() const { return m_hwnd; }

    // Programmatic save loading (also used for smoke tests / CLI arg)
    bool load_save_file(const std::wstring& path, bool quiet = false);

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT handle_message(UINT msg, WPARAM wParam, LPARAM lParam);

    bool init_d2d();
    bool ensure_render_target();
    void discard_render_target();
    void update_dpi(UINT dpi);

    float px_to_dip(int px) const { return static_cast<float>(px) * 96.0f / static_cast<float>(m_dpi); }
    D2D1_SIZE_F client_size_dips() const;

    // File / folder discovery & watching
    static std::wstring default_save_root();
    void scan_folder_slots(const std::wstring& root_dir, bool recursive);
    void open_file_dialog();
    void browse_folder_dialog();
    void quick_browse_latest();
    void poll_watched_file();
    static bool query_file_signature(const std::wstring& path, uint64_t& mtime, uint64_t& fsize);

    // State rebuild after loading a save
    void apply_parsed_save(const ParsedSave& ps);
    void rebuild_debug_filter();
    void set_temp_status(const std::wstring& msg, UINT duration_ms = 6000);

    // Painting & layout
    void on_paint();
    void draw_toolbar(D2D1_SIZE_F sz);
    void draw_banner(D2D1_SIZE_F sz, float top_y, float& out_bottom_y);
    void draw_tabs_and_body(D2D1_SIZE_F sz, float top_y, float bottom_y);
    void draw_stats_tab(const D2D1_RECT_F& area);
    void draw_debug_tab(const D2D1_RECT_F& area);
    void draw_status_bar(D2D1_SIZE_F sz);
    void draw_slot_dropdown_popup(D2D1_SIZE_F sz);
    void draw_tooltip(D2D1_SIZE_F sz);

    // Drawing primitives
    void fill_round_rect(const D2D1_RECT_F& r, float radius, D2D1_COLOR_F fill, D2D1_COLOR_F border, float stroke = 1.0f);
    void draw_text(const std::wstring& text, IDWriteTextFormat* fmt, const D2D1_RECT_F& r, D2D1_COLOR_F color, bool clip = false);
    float draw_badge(float x, float y, const std::wstring& text, D2D1_COLOR_F accent);

    // Input handling
    void on_mouse_move(float x, float y);
    void on_lbutton_down(float x, float y);
    void on_lbutton_up(float x, float y);
    void on_mouse_wheel(short delta, float x, float y);
    void on_char(wchar_t ch);
    void on_keydown(WPARAM vk);
    void clamp_scroll();

private:
    struct HitBox {
        int id = 0;
        D2D1_RECT_F rect{};
        std::wstring tooltip;
    };

    HINSTANCE m_hInst = nullptr;
    HWND m_hwnd = nullptr;
    UINT m_dpi = 96;

    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2dFactory;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwrite;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> m_rt;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brush;

    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtBody;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtBodyBold;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtSmall;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtBadge;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtH1;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtH2;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtScore;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtMono;

    // Application data state
    std::wstring m_currentPath;
    std::wstring m_currentDir;
    uint64_t m_lastMtime = 0;
    uint64_t m_lastSize = 0;
    bool m_hasFile = false;
    bool m_autoWatch = false;

    std::optional<ParsedSave> m_parsed;
    ScoreResult m_score;
    std::map<std::string, PropValue> m_values;

    std::vector<SaveSlotEntry> m_slots;
    bool m_dropdownOpen = false;
    float m_dropdownScroll = 0.0f;

    int m_activeTab = 0; // 0 = Statistics, 1 = Raw Inspector / Debug
    float m_scrollY[2] = {0.0f, 0.0f};
    float m_contentH[2] = {0.0f, 0.0f};
    float m_viewportH = 400.0f;
    D2D1_RECT_F m_scrollTrackRect{};
    D2D1_RECT_F m_scrollThumbRect{};
    bool m_draggingScroll = false;
    float m_dragStartY = 0.0f;
    float m_dragStartScroll = 0.0f;

    // Debug tab state
    std::wstring m_debugDiagText;
    std::vector<DebugRow> m_allDebugRows;
    std::vector<size_t> m_filteredDebugIdx;
    std::wstring m_searchQuery;
    bool m_searchFocused = false;
    D2D1_RECT_F m_searchBoxRect{};

    // Status & hover state
    std::wstring m_statusText;
    std::wstring m_tempStatusText;
    bool m_hasTempStatus = false;

    float m_mouseX = -1.0f;
    float m_mouseY = -1.0f;
    int m_hotId = 0;
    std::wstring m_activeTooltip;
    std::vector<HitBox> m_hitBoxes;
    D2D1_RECT_F m_dropdownBtnRect{};
    D2D1_RECT_F m_dropdownPopupRect{};
};

} // namespace sh2
