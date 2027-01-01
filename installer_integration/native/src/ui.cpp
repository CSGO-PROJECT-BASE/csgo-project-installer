// The installer window, drawn by hand so it looks like the launcher: its
// colours, its font (Fraunces Soft, carried inside the installer), a
// darkened backdrop with the brand and the four steps down the left, and
// rounded panels on the right. Shapes and pictures are drawn with GDI+, the
// text with GDI (which renders the .otf fonts and ClearType). The only real
// controls are the folder box and the details box.
#include <winsock2.h>
#include <windows.h>

#include "ui.hpp"

#include "i18n.hpp"
#include "other_way.hpp"
#include "resource_ids.h"
#include "util.hpp"

#include <commctrl.h>
#include <dwmapi.h>
#include <objidl.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <uxtheme.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>
#include <thread>
#include <atomic>

namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#include <gdiplus.h>

namespace csi {

namespace {

// The launcher's design tokens (ui/src/styles/tokens.css).
struct Rgb {
    BYTE r, g, b;
};
constexpr Rgb kBg{0x0b, 0x0e, 0x13};
constexpr Rgb kBgSecondary{0x11, 0x16, 0x1e};
constexpr Rgb kPanel{0x14, 0x1a, 0x23};
constexpr Rgb kPanelRaised{0x1a, 0x21, 0x2c};
constexpr Rgb kPanelHover{0x1f, 0x27, 0x33};
constexpr Rgb kPanelBorder{0x23, 0x2b, 0x36};
constexpr Rgb kInputBg{0x11, 0x16, 0x1e};
constexpr Rgb kAccent{0x4e, 0x82, 0xff};
constexpr Rgb kAccentHover{0x63, 0x94, 0xff};
constexpr Rgb kAccentDown{0x3f, 0x73, 0xf0};
constexpr Rgb kAccentWash{0x18, 0x24, 0x3c};
constexpr Rgb kAccentBorder{0x2f, 0x4c, 0x8c};
constexpr Rgb kText{0xf2, 0xf5, 0xf9};
constexpr Rgb kTextSecondary{0xa3, 0xae, 0xbf};
constexpr Rgb kMuted{0x6d, 0x78, 0x89};
constexpr Rgb kDisabled{0x4c, 0x55, 0x63};
constexpr Rgb kOverline{0x74, 0x80, 0x9a};
constexpr Rgb kGreen{0x3b, 0xcb, 0x73};
constexpr Rgb kRed{0xe3, 0x4b, 0x57};
constexpr Rgb kRedHover{0xea, 0x66, 0x70};
constexpr Rgb kRedDown{0xc9, 0x3a, 0x46};

COLORREF cref(Rgb c) { return RGB(c.r, c.g, c.b); }
Gdiplus::Color gcol(Rgb c, BYTE alpha = 255) { return Gdiplus::Color(alpha, c.r, c.g, c.b); }

// The window's size before scaling, in Windows' 96-per-inch units.
constexpr int kWidth = 880;
constexpr int kHeight = 540;
constexpr int kRail = 300;

const UINT_PTR kTimer = 1;
const UINT_PTR kCloseTimer = 2;
const wchar_t* const kClassName = L"CsgoProjectInstaller";

enum Target {
    None, Primary, Uninstall, Reinstall, Browse, CheckShortcut, CheckPrereq, DetailsLink,
    CopyLink, SendLink, HelpLink, RailHelp, Pause, SpeedLink, CheckFilesLink, InstallerUpdateLink, LanguageLink
};

struct Layout {
    RECT location{}, options{}, progress{}, log{};
    RECT path_field{}, browse{};
    RECT check_shortcut{}, check_prereq{};
    RECT details_link{}, copy_link{}, send_link{}, help_link{}, rail_help{};
    RECT pause{};
    RECT speed_link{}, check_files_link{}, installer_box{}, installer_link{}, language_link{};
    std::string speed_text, language_text;
    std::string details_text, send_text;
    RECT bar{};
    RECT primary{}, uninstall{}, reinstall{};
    bool show_location = true;
    bool show_options = true;
    bool show_help_link = true;
};

struct Fonts {
    HFONT body = nullptr, note = nullptr, overline = nullptr, status = nullptr, button = nullptr, word = nullptr,
          step = nullptr, step_small = nullptr, mono = nullptr, link = nullptr;
    void destroy()
    {
        for (HFONT* f : {&body, &note, &overline, &status, &button, &word, &step, &step_small, &mono, &link}) {
            if (*f) {
                DeleteObject(*f);
                *f = nullptr;
            }
        }
    }
};

struct Window {
    HWND hwnd = nullptr;
    HWND path_edit = nullptr;
    HWND log_edit = nullptr;
    Controller* controller = nullptr;
    double scale = 1.0;
    UINT dpi = 96;
    Fonts fonts;
    HBRUSH input_brush = nullptr;
    HBRUSH log_brush = nullptr;
    std::unique_ptr<Gdiplus::Bitmap> backdrop;
    std::unique_ptr<Gdiplus::Bitmap> mark;
    std::unique_ptr<Gdiplus::Bitmap> backdrop_scaled;  // cached at the current size
    View view;
    unsigned long long shown_version = ~0ULL;
    size_t shown_log_lines = ~static_cast<size_t>(0);
    std::string shown_log_last;
    Target hover = None;
    Target pressed = None;
    bool tracking = false;
    bool showing_message = false;
    bool closing = false;
    bool brand_fonts = false;  // Fraunces Soft loaded: always used for the wordmark
    bool brand_text = false;   // ...and for the rest too (its letters cover this language)
    StartOptions options;                  // how the installer was started
    bool auto_installer_tried = false;     // --update: the newer installer was fetched once
    bool auto_started = false;             // --update: the update has been started
    bool auto_done = false;                // --update: nothing more to do by itself
    double auto_since = 0;
    bool repair_started = false;           // --repair: the file check has been started
    bool repair_done = false;              // --repair: nothing more to do by itself
    // Taskbar button progress, keeping the PC awake, noticing changes.
    ITaskbarList3* taskbar = nullptr;
    UINT taskbar_created = 0;
    bool was_working = false;
    ReportState was_report = ReportState::None;
    bool report_dialog_due = false;
    std::wstring regular_face = L"Segoe UI", medium_face = L"Segoe UI Semibold", black_face = L"Segoe UI Black";
    std::wstring word_face = L"Segoe UI Black";

    int px(double value) const { return static_cast<int>(std::lround(value * scale)); }
};

Window* g_window = nullptr;
// Above zero while any dialog of ours is open: the timer then shows no other
// dialog and clicks are ignored, so dialogs never stack on each other.
int g_modal = 0;
struct ModalScope {
    ModalScope() { ++g_modal; }
    ~ModalScope() { --g_modal; }
    ModalScope(const ModalScope&) = delete;
    ModalScope& operator=(const ModalScope&) = delete;
};
WNDPROC g_edit_proc = nullptr;

// ---------------------------------------------------------------------------
// Resources
// ---------------------------------------------------------------------------
bool resource_bytes(int id, const void*& data, DWORD& size)
{
    HMODULE module = GetModuleHandleW(nullptr);
    HRSRC found = FindResourceW(module, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
    if (!found) {
        return false;
    }
    HGLOBAL loaded = LoadResource(module, found);
    size = SizeofResource(module, found);
    data = loaded ? LockResource(loaded) : nullptr;
    return data && size;
}

std::unique_ptr<Gdiplus::Bitmap> load_png(int id)
{
    const void* data = nullptr;
    DWORD size = 0;
    if (!resource_bytes(id, data, size)) {
        return nullptr;
    }
    IStream* stream = SHCreateMemStream(static_cast<const BYTE*>(data), size);
    if (!stream) {
        return nullptr;
    }
    std::unique_ptr<Gdiplus::Bitmap> bitmap(Gdiplus::Bitmap::FromStream(stream));
    stream->Release();
    if (!bitmap || bitmap->GetLastStatus() != Gdiplus::Ok) {
        return nullptr;
    }
    return bitmap;
}

bool face_available(const std::wstring& face)
{
    HDC dc = GetDC(nullptr);
    LOGFONTW lf = {};
    lf.lfCharSet = DEFAULT_CHARSET;
    wcsncpy_s(lf.lfFaceName, face.c_str(), LF_FACESIZE - 1);
    bool found = false;
    EnumFontFamiliesExW(
        dc, &lf, [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM param) -> int {
            *reinterpret_cast<bool*>(param) = true;
            return 0;
        },
        reinterpret_cast<LPARAM>(&found), 0);
    ReleaseDC(nullptr, dc);
    return found;
}

void load_brand_fonts(Window& w)
{
    // Fraunces Soft (the launcher's font, fixed weights made by the launcher's
    // tools/make_fraunces_soft.py): Regular and Bold are one family; Medium and
    // Black have names of their own.
    int loaded = 0;
    for (int id : {IDR_FONT_REGULAR, IDR_FONT_MEDIUM, IDR_FONT_BOLD, IDR_FONT_BLACK}) {
        const void* data = nullptr;
        DWORD size = 0;
        DWORD count = 0;
        if (resource_bytes(id, data, size) &&
            AddFontMemResourceEx(const_cast<void*>(data), size, nullptr, &count) != nullptr) {
            ++loaded;
        }
    }
    w.brand_fonts = loaded == 4 && face_available(L"Fraunces Soft");
}

// The faces for the current language: the launcher's own font where its
// letters cover the language, Windows' interface font otherwise (Segoe UI,
// or Microsoft YaHei UI for Chinese). The wordmark is always the launcher's.
void choose_faces(Window& w)
{
    w.brand_text = false;
    w.regular_face = L"Segoe UI";
    w.medium_face = L"Segoe UI Semibold";
    w.black_face = L"Segoe UI Black";
    w.word_face = L"Segoe UI Black";
    if (w.brand_fonts) {
        w.word_face = face_available(L"Fraunces Soft Black") ? L"Fraunces Soft Black" : L"Fraunces Soft";
        if (language_uses_brand_font()) {
            w.brand_text = true;
            w.regular_face = L"Fraunces Soft";
            w.medium_face = face_available(L"Fraunces Soft Medium") ? L"Fraunces Soft Medium" : L"Fraunces Soft";
            w.black_face = w.word_face;
        }
    }
    if (!w.brand_text && language() == "zh" && face_available(L"Microsoft YaHei UI")) {
        w.regular_face = w.medium_face = w.black_face = L"Microsoft YaHei UI";
    }
}

// Arabic reads right to left: every piece of text, dialog and message says so.
bool rtl() { return language_right_to_left(); }

// Letter spacing for the small capitals headings: only for scripts written
// letter by letter (it would break up joined Arabic, and Chinese has no capitals).
int heading_spacing(const Window& w)
{
    const std::string code = language();
    return code == "ar" || code == "zh" ? 0 : w.px(1.2);
}

int message_box(HWND owner, const std::string& value, UINT flags)
{
    return MessageBoxW(owner, widen(value).c_str(), widen(tr("title.installer")).c_str(),
                       flags | (rtl() ? MB_RTLREADING | MB_RIGHT : 0));
}

HFONT make_font(const std::wstring& face, int pixel_height, int weight, bool underline = false)
{
    return CreateFontW(-pixel_height, 0, 0, 0, weight, FALSE, underline, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face.c_str());
}

// Makes the letters in every size, for the screen's scaling.
void make_fonts(Window& w)
{
    w.fonts.destroy();
    const bool yahei = w.regular_face == L"Microsoft YaHei UI";
    const int medium_weight = w.brand_text ? FW_NORMAL : yahei ? FW_BOLD : FW_SEMIBOLD;
    w.fonts.body = make_font(w.regular_face, w.px(14), FW_NORMAL);
    w.fonts.note = make_font(w.regular_face, w.px(12.5), FW_NORMAL);
    w.fonts.link = make_font(w.regular_face, w.px(12.5), FW_NORMAL, true);
    w.fonts.overline = make_font(w.medium_face, w.px(11.5), medium_weight);
    w.fonts.status = make_font(w.medium_face, w.px(20), medium_weight);
    w.fonts.button = make_font(w.medium_face, w.px(14.5), medium_weight);
    w.fonts.word = make_font(w.word_face, w.px(27), w.brand_fonts ? FW_NORMAL : FW_BLACK);
    w.fonts.step = make_font(w.medium_face, w.px(14.5), medium_weight);
    w.fonts.step_small = make_font(w.regular_face, w.px(12), FW_NORMAL);
    w.fonts.mono = make_font(L"Consolas", w.px(12.5), FW_NORMAL);
    if (w.path_edit) {
        SendMessageW(w.path_edit, WM_SETFONT, reinterpret_cast<WPARAM>(w.fonts.body), TRUE);
    }
    if (w.log_edit) {
        SendMessageW(w.log_edit, WM_SETFONT, reinterpret_cast<WPARAM>(w.fonts.mono), TRUE);
    }
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------
RECT rect(const Window& w, double x, double y, double width, double height)
{
    RECT r;
    r.left = w.px(x);
    r.top = w.px(y);
    r.right = w.px(x + width);
    r.bottom = w.px(y + height);
    return r;
}

int measure(HFONT font, const std::string& value)
{
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, font);
    const std::wstring wide = widen(value);
    SIZE size{};
    GetTextExtentPoint32W(dc, wide.c_str(), static_cast<int>(wide.size()), &size);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    return size.cx;
}

std::string send_label(const View& v)
{
    switch (v.report_state) {
    case ReportState::Sending: return tr("send.sending");
    case ReportState::Sent: return tr("send.sent", {v.report_reference});
    case ReportState::Failed: return tr("send.again");
    default: return tr("send.default");
    }
}

// Works out where every button and text goes.
Layout layout(const Window& w)
{
    Layout l;
    const double left = kRail + 20;
    const double width = kWidth - left - 28;
    const View& v = w.view;
    l.show_location = !v.log_open;
    l.show_options = !v.log_open;

    l.location = rect(w, left, 28, width, 146);
    // Buttons grow to fit longer words in other languages.
    const double browse_width = std::max(94.0, measure(w.fonts.button, tr("button.browse")) / w.scale + 32);
    l.path_field = rect(w, left + 22, 28 + 78, width - 44 - browse_width - 10, 38);
    l.browse = rect(w, left + width - 22 - browse_width, 28 + 78, browse_width, 38);

    const double options_top = 28 + 146 + 12;
    const double options_height = v.show_update_panel ? 116 : 100;
    l.options = rect(w, left, options_top, width, options_height);
    if (v.show_update_panel) {
        l.check_shortcut = rect(w, left + 22, options_top + 84, width - 44, 22);
    } else {
        l.check_shortcut = rect(w, left + 22, options_top + 38, width - 44, 22);
        l.check_prereq = rect(w, left + 22, options_top + 66, width - 44, 22);
    }

    const double progress_top = options_top + options_height + 12;
    const double progress_bottom = kHeight - 84;
    l.progress = rect(w, left, progress_top, width, progress_bottom - progress_top);
    l.bar = rect(w, left + 22, progress_bottom - 50, width - 44 - 52, 6);
    // The row of links under the bar: Show details, and after a failure
    // Copy details, Send to the team, Get help on Discord.
    {
        const RECT row = rect(w, left + 22, progress_bottom - 30, width - 44, 18);
        l.details_text = v.log_open ? tr("link.hide_details") : tr("link.show_details");
        l.send_text = send_label(v);
        // Longer words in some languages: the gaps close up first, and if the
        // row still does not fit, "Get help on Discord" is left to the one
        // under the steps.
        const int details_w = measure(w.fonts.link, l.details_text);
        const int copy_w = measure(w.fonts.link, tr("link.copy_details"));
        const int send_w = measure(w.fonts.link, l.send_text);
        const int help_w = measure(w.fonts.link, tr("link.help"));
        const int room = row.right - row.left;
        int gap = w.px(18);
        l.show_help_link = true;
        if (v.failed) {
            if (details_w + copy_w + send_w + help_w + 3 * gap > room) {
                gap = w.px(10);
            }
            if (details_w + copy_w + send_w + help_w + 3 * gap > room) {
                l.show_help_link = false;
            }
        }
        int x = row.left;
        auto place = [&](RECT& r, int text_width) {
            r = {x, row.top, x + text_width, row.bottom};
            x += text_width + gap;
        };
        place(l.details_link, details_w);
        if (v.failed) {
            place(l.copy_link, copy_w);
            place(l.send_link, send_w);
            if (l.show_help_link) {
                place(l.help_link, help_w);
            }
        }
    }
    l.rail_help = rect(w, 36, kHeight - 74, kRail - 60, 18);
    {
        const int text_width = std::min<int>(measure(w.fonts.link, tr("rail.help")), l.rail_help.right - l.rail_help.left);
        l.rail_help.right = l.rail_help.left + text_width;
    }
    // The language, at the bottom of the rail by the version.
    for (const auto& language_entry : languages()) {
        if (language_entry.first == language()) {
            l.language_text = language_entry.second;
        }
    }
    {
        const RECT row = rect(w, 36, kHeight - 46, kRail - 36 - 24, 20);
        const int text_width = measure(w.fonts.link, l.language_text);
        l.language_link = {row.right - text_width, row.top, row.right, row.bottom};
    }
    // The speed limit, at the right of the shortcut row (both modes).
    l.speed_text = v.speed_limit_mbps > 0 ? tr("speed.limit", {std::to_string(v.speed_limit_mbps)}) : tr("speed.none");
    {
        const int text_width = measure(w.fonts.link, l.speed_text);
        l.speed_link = {l.check_shortcut.right - text_width, l.check_shortcut.top, l.check_shortcut.right,
                        l.check_shortcut.bottom};
    }
    // "Check and fix files", at the top right of the update panel.
    if (v.show_update_panel) {
        const int text_width = measure(w.fonts.link, tr("link.check_files"));
        const RECT row = rect(w, left + 22, options_top + 16, width - 44, 18);
        l.check_files_link = {row.right - text_width, row.top, row.right, row.bottom};
    }
    // A newer installer: a small box in the rail, under the steps.
    if (!v.installer_update.empty()) {
        l.installer_box = rect(w, 30, 414, 244, 38);
        l.installer_link = rect(w, 42, 431, 220, 16);
    }
    l.log = rect(w, left, 28, width, progress_top - 28 - 12);

    // Footer, right-aligned: [Reinstall from scratch] [Uninstall] [Install].
    const double footer_y = kHeight - 28 - 42;
    double right = kWidth - 28;
    auto fit = [&](const std::string& label, double least) {
        return std::max(least, measure(w.fonts.button, label) / w.scale + 36);
    };
    const double primary_width = fit(v.primary_label, 164);
    l.primary = rect(w, right - primary_width, footer_y, primary_width, 42);
    right -= primary_width + 12;
    if (v.show_uninstall) {
        const double uninstall_width = fit(tr("button.uninstall"), 112);
        l.uninstall = rect(w, right - uninstall_width, footer_y, uninstall_width, 42);
        right -= uninstall_width + 20;
    }
    if (v.working && v.can_pause) {
        const double pause_width = fit(tr("button.pause"), 112);
        l.pause = rect(w, right - pause_width, footer_y, pause_width, 42);
    }
    if (v.show_reinstall) {
        const double reinstall_width = std::max(150.0, measure(w.fonts.link, tr("link.reinstall")) / w.scale + 4);
        l.reinstall = rect(w, right - reinstall_width, footer_y + 12, reinstall_width, 18);
    }
    return l;
}

bool inside(const RECT& r, int x, int y)
{
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

// Which button is under the mouse.
Target hit(const Window& w, int x, int y)
{
    const Layout l = layout(w);
    const View& v = w.view;
    const bool locked = v.working;
    if (inside(l.primary, x, y)) return v.primary_enabled && !(locked && !v.finished) ? Primary : None;
    if (v.show_uninstall && !locked && inside(l.uninstall, x, y)) return Uninstall;
    if (v.show_reinstall && !locked && inside(l.reinstall, x, y)) return Reinstall;
    if (l.show_location && !locked && !v.finished && inside(l.browse, x, y)) return Browse;
    // The speed limit sits at the right end of the shortcut row: it is tested first.
    if (l.show_options && inside(l.speed_link, x, y)) return SpeedLink;
    if (l.show_options && !locked && !v.finished && inside(l.check_shortcut, x, y)) return CheckShortcut;
    if (l.show_options && !locked && !v.finished && !v.show_update_panel && v.show_prereq_option &&
        inside(l.check_prereq, x, y))
        return CheckPrereq;
    if (inside(l.details_link, x, y)) return DetailsLink;
    if (v.failed && inside(l.copy_link, x, y)) return CopyLink;
    if (v.failed && inside(l.send_link, x, y) &&
        (v.report_state == ReportState::None || v.report_state == ReportState::Failed))
        return SendLink;
    if (v.failed && l.show_help_link && inside(l.help_link, x, y)) return HelpLink;
    if (inside(l.rail_help, x, y)) return RailHelp;
    if (!locked && inside(l.language_link, x, y)) return LanguageLink;
    if (l.show_options && v.show_update_panel && !locked && inside(l.check_files_link, x, y)) return CheckFilesLink;
    if (!v.installer_update.empty() && !locked && inside(l.installer_box, x, y)) return InstallerUpdateLink;
    if (v.working && v.can_pause && inside(l.pause, x, y)) return Pause;
    return None;
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------
void rounded(Gdiplus::GraphicsPath& path, const RECT& r, float radius)
{
    const float x = static_cast<float>(r.left), y = static_cast<float>(r.top);
    const float width = static_cast<float>(r.right - r.left), height = static_cast<float>(r.bottom - r.top);
    const float d = std::min(radius * 2, std::min(width, height));
    if (d <= 0.5f) {
        path.AddRectangle(Gdiplus::RectF(x, y, width, height));
        return;
    }
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + width - d, y, d, d, 270, 90);
    path.AddArc(x + width - d, y + height - d, d, d, 0, 90);
    path.AddArc(x, y + height - d, d, d, 90, 90);
    path.CloseFigure();
}

void fill_round(Gdiplus::Graphics& g, const RECT& r, float radius, Gdiplus::Color fill, const Gdiplus::Color* border = nullptr,
                float border_width = 1)
{
    Gdiplus::GraphicsPath path;
    rounded(path, r, radius);
    Gdiplus::SolidBrush brush(fill);
    g.FillPath(&brush, &path);
    if (border) {
        Gdiplus::GraphicsPath inner;
        RECT in = r;
        in.right -= 1;
        in.bottom -= 1;
        rounded(inner, in, radius);
        Gdiplus::Pen pen(*border, border_width);
        g.DrawPath(&pen, &inner);
    }
}

void text(HDC dc, HFONT font, Rgb color, RECT r, const std::string& value, UINT flags = DT_LEFT | DT_TOP | DT_NOPREFIX)
{
    // Arabic paragraphs start at the right. (Single-line labels keep their
    // place, beside the markers and boxes they belong to.)
    if (rtl() && (flags & DT_WORDBREAK) && !(flags & (DT_CENTER | DT_RIGHT))) {
        flags |= DT_RIGHT;
    }
    SelectObject(dc, font);
    SetTextColor(dc, cref(color));
    const std::wstring wide = widen(value);
    DrawTextW(dc, wide.c_str(), static_cast<int>(wide.size()), &r, flags | DT_NOPREFIX | (rtl() ? DT_RTLREADING : 0));
}


// Makes the picture behind the window in the right size.
void ensure_backdrop(Window& w, int width, int height)
{
    if (!w.backdrop) {
        return;
    }
    if (w.backdrop_scaled && static_cast<int>(w.backdrop_scaled->GetWidth()) == width &&
        static_cast<int>(w.backdrop_scaled->GetHeight()) == height) {
        return;
    }
    // Cover the window, mirrored so the figure stands in the left-hand rail
    // looking in towards the panels.
    w.backdrop_scaled.reset(new Gdiplus::Bitmap(width, height, PixelFormat32bppPARGB));
    Gdiplus::Graphics g(w.backdrop_scaled.get());
    g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    const double source_w = w.backdrop->GetWidth(), source_h = w.backdrop->GetHeight();
    const double fit = std::max(width / source_w, height / source_h);
    const double draw_w = source_w * fit, draw_h = source_h * fit;
    const double offset_y = (height - draw_h) * 0.42;
    g.TranslateTransform(static_cast<float>(draw_w), static_cast<float>(offset_y));
    g.ScaleTransform(-1, 1);
    g.DrawImage(w.backdrop.get(), Gdiplus::RectF(0, 0, static_cast<float>(draw_w), static_cast<float>(draw_h)));
    g.ResetTransform();
    // Darker towards the panels so they read cleanly.
    Gdiplus::LinearGradientBrush shade(Gdiplus::PointF(0, 0), Gdiplus::PointF(static_cast<float>(width), 0),
                                       gcol(kBg, 40), gcol(kBg, 190));
    g.FillRectangle(&shade, 0, 0, width, height);
}

void draw_check(Gdiplus::Graphics& g, const RECT& box, bool on, bool enabled, bool hover)
{
    if (on) {
        const Gdiplus::Color fill = enabled ? gcol(hover ? kAccentHover : kAccent) : gcol(kDisabled);
        fill_round(g, box, 4, fill);
        Gdiplus::Pen pen(gcol(kText), std::max(1.6f, (box.right - box.left) / 9.0f));
        pen.SetLineJoin(Gdiplus::LineJoinRound);
        pen.SetStartCap(Gdiplus::LineCapRound);
        pen.SetEndCap(Gdiplus::LineCapRound);
        const float x = static_cast<float>(box.left), y = static_cast<float>(box.top);
        const float s = static_cast<float>(box.right - box.left);
        Gdiplus::PointF points[] = {{x + s * 0.26f, y + s * 0.52f}, {x + s * 0.43f, y + s * 0.68f},
                                    {x + s * 0.74f, y + s * 0.34f}};
        g.DrawLines(&pen, points, 3);
    } else {
        const Gdiplus::Color border = gcol(hover && enabled ? kAccentBorder : kPanelBorder);
        fill_round(g, box, 4, gcol(kInputBg), &border, 1.5f);
    }
}

// Draws the round marker of one step.
void draw_step_marker(Gdiplus::Graphics& g, HDC, const RECT& r, StepState state)
{
    Gdiplus::Color fill = gcol(kPanelRaised);
    Gdiplus::Color border = gcol(kPanelBorder);
    switch (state) {
    case StepState::Active: fill = gcol(kAccent); border = gcol(kAccent); break;
    case StepState::Done: fill = gcol(kGreen); border = gcol(kGreen); break;
    case StepState::Failed: fill = gcol(kRed); border = gcol(kRed); break;
    case StepState::Skipped: fill = gcol(kBgSecondary); border = gcol(kPanelBorder); break;
    default: break;
    }
    Gdiplus::SolidBrush brush(fill);
    g.FillEllipse(&brush, static_cast<float>(r.left), static_cast<float>(r.top), static_cast<float>(r.right - r.left),
                  static_cast<float>(r.bottom - r.top));
    Gdiplus::Pen pen(border, 1.2f);
    g.DrawEllipse(&pen, static_cast<float>(r.left), static_cast<float>(r.top),
                  static_cast<float>(r.right - r.left - 1), static_cast<float>(r.bottom - r.top - 1));
    const float s = static_cast<float>(r.right - r.left);
    const float x = static_cast<float>(r.left), y = static_cast<float>(r.top);
    Gdiplus::Pen mark(gcol(kText), std::max(1.6f, s / 11));
    mark.SetStartCap(Gdiplus::LineCapRound);
    mark.SetEndCap(Gdiplus::LineCapRound);
    mark.SetLineJoin(Gdiplus::LineJoinRound);
    if (state == StepState::Done) {
        Gdiplus::PointF points[] = {{x + s * 0.3f, y + s * 0.52f}, {x + s * 0.45f, y + s * 0.66f},
                                    {x + s * 0.71f, y + s * 0.38f}};
        g.DrawLines(&mark, points, 3);
    } else if (state == StepState::Failed) {
        g.DrawLine(&mark, x + s * 0.35f, y + s * 0.35f, x + s * 0.65f, y + s * 0.65f);
        g.DrawLine(&mark, x + s * 0.65f, y + s * 0.35f, x + s * 0.35f, y + s * 0.65f);
    } else if (state == StepState::Skipped) {
        Gdiplus::Pen dash(gcol(kMuted), std::max(1.4f, s / 12));
        dash.SetStartCap(Gdiplus::LineCapRound);
        dash.SetEndCap(Gdiplus::LineCapRound);
        g.DrawLine(&dash, x + s * 0.34f, y + s * 0.5f, x + s * 0.66f, y + s * 0.5f);
    }
}

// Draws the whole window.
void paint(Window& w, HDC target)
{
    RECT client;
    GetClientRect(w.hwnd, &client);
    const int width = client.right, height = client.bottom;
    if (width <= 0 || height <= 0) {
        return;
    }
    HDC dc = CreateCompatibleDC(target);
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(target, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old_bitmap = SelectObject(dc, bitmap);
    const View& v = w.view;
    const Layout l = layout(w);
    const bool locked = v.working;
    const bool inputs_on = !locked && !v.finished;

    // Shapes and pictures first (GDI+), then all the text (GDI).
    {
        Gdiplus::Graphics g(dc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        Gdiplus::SolidBrush bg(gcol(kBg));
        g.FillRectangle(&bg, 0, 0, width, height);
        ensure_backdrop(w, width, height);
        if (w.backdrop_scaled) {
            g.DrawImage(w.backdrop_scaled.get(), 0, 0);
        }
        // A thin line between the rail and the panels.
        Gdiplus::Pen divider(gcol(kPanelBorder, 120), 1);
        g.DrawLine(&divider, w.px(kRail), w.px(28), w.px(kRail), height - w.px(28));

        if (w.mark) {
            const int size = w.px(52);
            g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            g.DrawImage(w.mark.get(), w.px(34), w.px(36), size, size);
        }

        // Steps down the rail, joined by a line.
        for (int i = 0; i < StepCount; ++i) {
            const RECT marker = rect(w, 36, 216 + i * 56, 24, 24);
            if (i + 1 < StepCount) {
                const bool done = v.steps[i] == StepState::Done || v.steps[i] == StepState::Skipped;
                Gdiplus::Pen line(gcol(done ? kAccentBorder : kPanelBorder), std::max(1.0f, static_cast<float>(w.scale * 1.5)));
                const float cx = (marker.left + marker.right) / 2.0f;
                g.DrawLine(&line, cx, static_cast<float>(marker.bottom + w.px(4)), cx,
                           static_cast<float>(marker.bottom + w.px(30)));
            }
            draw_step_marker(g, dc, marker, v.steps[i]);
        }
        if (!v.installer_update.empty()) {
            const Gdiplus::Color border = gcol(kAccentBorder);
            fill_round(g, l.installer_box, static_cast<float>(w.px(8)),
                       gcol(w.hover == InstallerUpdateLink ? kAccentBorder : kAccentWash, 235), &border);
        }

        if (l.show_location) {
            const Gdiplus::Color border = gcol(kPanelBorder);
            fill_round(g, l.location, static_cast<float>(w.px(10)), gcol(kPanel, 238), &border);
            RECT field = l.path_field;
            const Gdiplus::Color field_border = gcol(kPanelBorder);
            fill_round(g, field, static_cast<float>(w.px(7)), gcol(kInputBg), &field_border);
            const bool hover = w.hover == Browse && inputs_on;
            fill_round(g, l.browse, static_cast<float>(w.px(7)), gcol(inputs_on ? (hover ? kPanelHover : kPanelRaised) : kBgSecondary));
        }
        if (l.show_options) {
            const Gdiplus::Color border = gcol(kPanelBorder);
            fill_round(g, l.options, static_cast<float>(w.px(10)), gcol(kPanel, 238), &border);
            const int box = w.px(18);
            RECT r = l.check_shortcut;
            RECT check = {r.left, r.top + (r.bottom - r.top - box) / 2, r.left + box, r.top + (r.bottom - r.top - box) / 2 + box};
            draw_check(g, check, w.controller->shortcut(), inputs_on, w.hover == CheckShortcut);
            if (!v.show_update_panel && v.show_prereq_option) {
                r = l.check_prereq;
                check = {r.left, r.top + (r.bottom - r.top - box) / 2, r.left + box, r.top + (r.bottom - r.top - box) / 2 + box};
                draw_check(g, check, w.controller->prerequisites_on(), inputs_on, w.hover == CheckPrereq);
            }
        }
        if (v.log_open) {
            const Gdiplus::Color border = gcol(kPanelBorder);
            fill_round(g, l.log, static_cast<float>(w.px(10)), gcol(kBgSecondary, 245), &border);
        }
        {
            const Gdiplus::Color border = gcol(kPanelBorder);
            fill_round(g, l.progress, static_cast<float>(w.px(10)), gcol(kPanel, 238), &border);
            // The bar: a track, the done part, or a moving piece while the
            // length of the job is not known.
            fill_round(g, l.bar, static_cast<float>(w.px(3)), gcol(kPanelRaised));
            const int bar_width = l.bar.right - l.bar.left;
            const Rgb tone = v.progress_tone == Tone::Good ? kGreen : v.progress_tone == Tone::Bad ? kRed : kAccent;
            if (v.busy) {
                const double t = (GetTickCount() % 1600) / 1600.0;
                const int piece = bar_width / 4;
                const int start = static_cast<int>((bar_width + piece) * t) - piece;
                RECT moving = {l.bar.left + std::max(0, start), l.bar.top, l.bar.left + std::min(bar_width, start + piece),
                               l.bar.bottom};
                if (moving.right > moving.left) {
                    fill_round(g, moving, static_cast<float>(w.px(3)), gcol(tone));
                }
            } else if (v.progress > 0) {
                RECT done = l.bar;
                done.right = l.bar.left + std::max(w.px(6), static_cast<int>(bar_width * v.progress / 100.0));
                fill_round(g, done, static_cast<float>(w.px(3)), gcol(tone));
            }
        }

        // Buttons.
        {
            const bool enabled = v.primary_enabled && !(locked && !v.finished);
            Rgb fill = kAccent;
            if (!enabled) {
                fill = kPanelRaised;
            } else if (w.pressed == Primary && w.hover == Primary) {
                fill = kAccentDown;
            } else if (w.hover == Primary) {
                fill = kAccentHover;
            }
            if (v.finished && enabled) {
                fill = w.hover == Primary ? Rgb{0x52, 0xd6, 0x86} : kGreen;
            }
            fill_round(g, l.primary, static_cast<float>(w.px(8)), gcol(fill));
            if (v.show_uninstall) {
                const bool on = !locked;
                const Gdiplus::Color border = gcol(on ? (w.hover == Uninstall ? kRedHover : kRed) : kDisabled, on ? 255 : 160);
                fill_round(g, l.uninstall, static_cast<float>(w.px(8)),
                           gcol(w.hover == Uninstall && on ? Rgb{0x3a, 0x16, 0x1b} : kBg, 200), &border, 1.2f);
            }
            if (v.working && v.can_pause) {
                fill_round(g, l.pause, static_cast<float>(w.px(8)), gcol(w.hover == Pause ? kPanelHover : kPanelRaised));
            }
        }
    }

    // Text.
    SetBkMode(dc, TRANSPARENT);
    // Brand.
    {
        const int x = w.px(34), y = w.px(100);
        text(dc, w.fonts.word, kText, {x, y, w.px(kRail - 10), y + w.px(34)}, "CS:GO");
        text(dc, w.fonts.word, kAccent, {x, y + w.px(30), w.px(kRail - 10), y + w.px(64)}, "PROJECT");
        SetTextCharacterExtra(dc, heading_spacing(w) ? w.px(1.5) : 0);
        text(dc, w.fonts.overline, kOverline, {x + 1, y + w.px(68), w.px(kRail), y + w.px(86)}, v.subtitle);
        SetTextCharacterExtra(dc, 0);
    }
    // Step names.
    static const char* names[] = {"step.parts", "step.download", "step.install", "step.latest"};
    for (int i = 0; i < StepCount; ++i) {
        const RECT marker = rect(w, 36, 216 + i * 56, 24, 24);
        const StepState state = v.steps[i];
        const Rgb color = state == StepState::Active ? kText
                          : state == StepState::Done ? kTextSecondary
                          : state == StepState::Failed ? kRed
                                                       : kMuted;
        if (state == StepState::Waiting || state == StepState::Active) {
            text(dc, w.fonts.note, state == StepState::Active ? kText : kMuted, marker, std::to_string(i + 1),
                 DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        const int x = marker.right + w.px(14);
        const bool has_sub = state != StepState::Waiting;
        const int label_top = has_sub ? marker.top - w.px(5) : marker.top;
        text(dc, w.fonts.step, color, {x, label_top, w.px(kRail - 10), label_top + (marker.bottom - marker.top)},
             tr(names[i]), DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        const std::string sub = state == StepState::Active    ? tr("step.active")
                                : state == StepState::Done    ? tr("step.done")
                                : state == StepState::Skipped ? tr("step.skipped")
                                : state == StepState::Failed  ? tr("step.failed")
                                                              : std::string();
        text(dc, w.fonts.step_small, state == StepState::Failed ? kRed : kMuted,
             {x, marker.top + w.px(15), w.px(kRail - 10), marker.top + w.px(32)}, sub, DT_SINGLELINE);
    }
    text(dc, w.fonts.note, kMuted, {w.px(36), l.language_link.top, l.language_link.left - w.px(8), l.language_link.bottom},
         tr("rail.version", {kInstallerVersion}), DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    text(dc, w.fonts.link, locked ? kDisabled : (w.hover == LanguageLink ? kAccentHover : kTextSecondary), l.language_link,
         l.language_text, DT_SINGLELINE | DT_VCENTER);
    text(dc, w.fonts.link, w.hover == RailHelp ? kAccentHover : kTextSecondary, l.rail_help, tr("rail.help"),
         DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    if (!v.installer_update.empty()) {
        text(dc, w.fonts.step_small, kText,
             {l.installer_box.left + w.px(12), l.installer_box.top + w.px(4), l.installer_box.right - w.px(8),
              l.installer_box.top + w.px(18)},
             tr("installer.newer", {v.installer_update}), DT_SINGLELINE | DT_END_ELLIPSIS);
        text(dc, w.fonts.link, kAccentHover, l.installer_link,
             v.installer_downloading ? tr("installer.getting_it") : tr("installer.update"),
             DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    }

    auto overline = [&](const RECT& panel, const std::string& title) {
        SetTextCharacterExtra(dc, heading_spacing(w));
        text(dc, w.fonts.overline, kOverline, {panel.left + w.px(22), panel.top + w.px(18), panel.right, panel.top + w.px(34)},
             title, DT_SINGLELINE);
        SetTextCharacterExtra(dc, 0);
    };
    if (l.show_location) {
        overline(l.location, tr("overline.location"));
        text(dc, w.fonts.note, kTextSecondary,
             {l.location.left + w.px(22), l.location.top + w.px(38), l.location.right - w.px(22), l.location.top + w.px(74)},
             v.location_note, DT_WORDBREAK);
        text(dc, w.fonts.button, inputs_on ? kText : kDisabled, l.browse, tr("button.browse"),
             DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        text(dc, w.fonts.note, v.drive_warn ? kRed : kMuted,
             {l.location.left + w.px(22), l.path_field.bottom + w.px(8), l.location.right - w.px(22), l.location.bottom - w.px(4)},
             v.drive_note, DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    if (l.show_options) {
        if (v.show_update_panel) {
            overline(l.options, tr("overline.update"));
            text(dc, w.fonts.note,
                 v.update_tone == Tone::Bad ? kRed : v.update_tone == Tone::Normal ? kText : kTextSecondary,
                 {l.options.left + w.px(22), l.options.top + w.px(36), l.options.right - w.px(22), l.check_shortcut.top - w.px(2)},
                 v.update_summary, DT_WORDBREAK | DT_END_ELLIPSIS);
        } else {
            overline(l.options, tr("overline.options"));
        }
        const int label_x = w.px(18 + 12);
        RECT r = l.check_shortcut;
        r.left += label_x;
        r.right = l.speed_link.left - w.px(12);
        text(dc, w.fonts.link, w.hover == SpeedLink ? kAccentHover : kTextSecondary, l.speed_link, l.speed_text,
             DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
        if (v.show_update_panel) {
            text(dc, w.fonts.link, v.working ? kDisabled : (w.hover == CheckFilesLink ? kAccentHover : kTextSecondary),
                 l.check_files_link, tr("link.check_files"), DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
        }
        text(dc, w.fonts.body, inputs_on ? kText : kMuted, r, tr("option.shortcut"),
             DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        if (!v.show_update_panel && v.show_prereq_option) {
            r = l.check_prereq;
            r.left += label_x;
            text(dc, w.fonts.body, inputs_on ? kText : kMuted, r,
                 tr("option.parts"),
                 DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        }
    }
    if (v.log_open) {
        overline(l.log, tr("overline.details"));
    }
    // Progress panel.
    {
        const RECT& p = l.progress;
        const Rgb status_color = v.status_tone == Tone::Good ? kGreen : v.status_tone == Tone::Bad ? kRed : kText;
        text(dc, w.fonts.status, status_color, {p.left + w.px(22), p.top + w.px(20), p.right - w.px(22), p.top + w.px(48)},
             v.status, DT_SINGLELINE | DT_END_ELLIPSIS);
        std::string detail = v.detail;
        text(dc, w.fonts.note, kTextSecondary,
             {p.left + w.px(22), p.top + w.px(50), p.right - w.px(22), l.bar.top - w.px(6)}, detail,
             DT_WORDBREAK | DT_END_ELLIPSIS);
        if (!v.busy && v.progress > 0) {
            char percent[16];
            std::snprintf(percent, sizeof(percent), "%d%%", static_cast<int>(v.progress));
            text(dc, w.fonts.note, kTextSecondary,
                 {l.bar.right + w.px(8), l.bar.top - w.px(8), p.right - w.px(22), l.bar.bottom + w.px(8)}, percent,
                 DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        }
        text(dc, w.fonts.link, w.hover == DetailsLink ? kTextSecondary : kMuted, l.details_link, l.details_text,
             DT_SINGLELINE | DT_VCENTER);
        if (v.failed) {
            text(dc, w.fonts.link, w.hover == CopyLink ? kText : kTextSecondary, l.copy_link, tr("link.copy_details"),
                 DT_SINGLELINE | DT_VCENTER);
            const Rgb send_colour = v.report_state == ReportState::Sent      ? kGreen
                                    : v.report_state == ReportState::Sending ? kMuted
                                    : w.hover == SendLink                    ? kAccentHover
                                                                             : kAccent;
            text(dc, w.fonts.link, send_colour, l.send_link, l.send_text, DT_SINGLELINE | DT_VCENTER);
            if (l.show_help_link) {
                text(dc, w.fonts.link, w.hover == HelpLink ? kAccentHover : kAccent, l.help_link, tr("link.help"),
                     DT_SINGLELINE | DT_VCENTER);
            }
        }
    }
    // Footer.
    {
        const bool enabled = v.primary_enabled && !(locked && !v.finished);
        text(dc, w.fonts.button, enabled ? (v.finished ? Rgb{0x07, 0x1a, 0x0f} : kText) : kDisabled, l.primary,
             v.primary_label, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if (v.show_uninstall) {
            text(dc, w.fonts.button, !locked ? (w.hover == Uninstall ? kRedHover : kRed) : kDisabled, l.uninstall,
                 tr("button.uninstall"), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        if (v.show_reinstall) {
            text(dc, w.fonts.link, !locked ? (w.hover == Reinstall ? kTextSecondary : kMuted) : kDisabled, l.reinstall,
                 tr("link.reinstall"), DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        }
        if (v.working && v.can_pause) {
            text(dc, w.fonts.button, kText, l.pause, tr("button.pause"), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }

    BitBlt(target, 0, 0, width, height, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old_bitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

// ---------------------------------------------------------------------------
// Keeping the real controls in step with the view
// ---------------------------------------------------------------------------
void place_controls(Window& w)
{
    const Layout l = layout(w);
    const View& v = w.view;
    const int pad = w.px(10);
    RECT field = l.path_field;
    const int edit_height = w.px(20);
    SetWindowPos(w.path_edit, nullptr, field.left + pad, field.top + (field.bottom - field.top - edit_height) / 2,
                 field.right - field.left - 2 * pad, edit_height, SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(w.path_edit, l.show_location ? SW_SHOW : SW_HIDE);
    EnableWindow(w.path_edit, !v.working && !v.finished);
    RECT log = l.log;
    SetWindowPos(w.log_edit, nullptr, log.left + w.px(16), log.top + w.px(40), log.right - log.left - w.px(24),
                 log.bottom - log.top - w.px(50), SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(w.log_edit, v.log_open ? SW_SHOW : SW_HIDE);
}

// Puts a text on the clipboard.
void set_clipboard(HWND hwnd, const std::string& value)
{
    const std::wstring wide = widen(value);
    if (!OpenClipboard(hwnd)) {
        return;
    }
    EmptyClipboard();
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (wide.size() + 1) * sizeof(wchar_t));
    if (memory) {
        void* target = GlobalLock(memory);
        if (target) {
            memcpy(target, wide.c_str(), (wide.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(memory);
            if (!SetClipboardData(CF_UNICODETEXT, memory)) {
                GlobalFree(memory);
            }
        } else {
            GlobalFree(memory);
        }
    }
    CloseClipboard();
}

// A Windows task dialog: a heading, text, and big buttons with a line
// under each. Returns the chosen button's id (IDCANCEL when closed). `enter`: the
// button the Enter key presses, 0 for the first. Whatever undoes something or
// starts something big must never be it: a question can come up while somebody types.
int task_dialog(HWND owner, const std::string& title, const std::string& heading, const std::string& body,
                PCWSTR icon, const std::vector<std::pair<int, std::string>>& buttons, bool with_close = true, int enter = 0)
{
    ModalScope modal;
    const std::wstring wide_title = widen(title), wide_heading = widen(heading), wide_body = widen(body);
    std::vector<std::wstring> labels;
    for (const auto& button : buttons) {
        labels.push_back(widen(button.second));
    }
    std::vector<TASKDIALOG_BUTTON> list;
    for (size_t i = 0; i < buttons.size(); ++i) {
        list.push_back({buttons[i].first, labels[i].c_str()});
    }
    TASKDIALOGCONFIG config = {};
    config.cbSize = sizeof(config);
    config.hwndParent = owner;
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW |
                     (list.empty() ? 0 : TDF_USE_COMMAND_LINKS) | (rtl() ? TDF_RTL_LAYOUT : 0);
    config.dwCommonButtons = with_close ? TDCBF_CLOSE_BUTTON : 0;
    config.pszWindowTitle = wide_title.c_str();
    config.pszMainIcon = icon;
    config.pszMainInstruction = wide_heading.c_str();
    config.pszContent = wide_body.c_str();
    config.cButtons = static_cast<UINT>(list.size());
    config.pButtons = list.empty() ? nullptr : list.data();
    config.nDefaultButton = enter;
    int chosen = IDCANCEL;
    if (SUCCEEDED(TaskDialogIndirect(&config, &chosen, nullptr, nullptr))) {
        return chosen;
    }
    // Without the task dialog (very unusual): a plain message.
    MessageBoxW(owner, (wide_heading + L"\n\n" + wide_body).c_str(), wide_title.c_str(),
                MB_OK | (rtl() ? MB_RTLREADING | MB_RIGHT : 0));
    return IDCANCEL;
}

void open_help(Window& w)
{
    if (!open_url_as_player(w.controller->help_url())) {
        ModalScope modal;
        message_box(w.hwnd, tr("help.open_address", {w.controller->help_url()}), MB_OK | MB_ICONINFORMATION);
    }
}

void copy_details(Window& w)
{
    const std::string report = w.controller->report_text();
    if (report.empty()) {
        return;
    }
    set_clipboard(w.hwnd, report);
    if (task_dialog(w.hwnd, tr("title.installer"), tr("copied.heading"), tr("copied.body"), TD_INFORMATION_ICON,
                    {{103, tr("dialog.open_discord")}}) == 103) {
        open_help(w);
    }
}

// Keeps the taskbar button, the PC's sleep and the report dialogs in step
// with what just changed.
void after_change(Window& w)
{
    const View& v = w.view;
    // A PC that goes to sleep in the middle of a 30 GB download is the most
    // common reason one "stops": stay awake while working.
    if (v.working != w.was_working) {
        SetThreadExecutionState(ES_CONTINUOUS | (v.working ? ES_SYSTEM_REQUIRED : 0));
        if (!v.working && GetForegroundWindow() != w.hwnd) {
            // Finished, failed or paused while the player was elsewhere.
            FLASHWINFO flash = {sizeof(flash), w.hwnd, FLASHW_ALL | FLASHW_TIMERNOFG, 0, 0};
            FlashWindowEx(&flash);
        }
        w.was_working = v.working;
    }
    if (w.taskbar) {
        const ULONGLONG value = static_cast<ULONGLONG>(v.progress * 10);
        if (v.working && v.busy) {
            w.taskbar->SetProgressState(w.hwnd, TBPF_INDETERMINATE);
        } else if (v.working || v.paused || (v.failed && !v.finished)) {
            w.taskbar->SetProgressState(w.hwnd, v.working ? TBPF_NORMAL : v.paused ? TBPF_PAUSED : TBPF_ERROR);
            w.taskbar->SetProgressValue(w.hwnd, std::max<ULONGLONG>(value, v.working ? 0 : 1), 1000);
        } else {
            w.taskbar->SetProgressState(w.hwnd, TBPF_NOPROGRESS);
        }
    }
    if (v.report_state != w.was_report) {
        if (v.report_state == ReportState::Sent || v.report_state == ReportState::Failed) {
            w.report_dialog_due = true;
        }
        w.was_report = v.report_state;
    }
}

// The window with the details of a problem.
void report_dialog(Window& w)
{
    const View& v = w.view;
    if (v.report_state == ReportState::Sent) {
        set_clipboard(w.hwnd, v.report_reference);
        const int chosen = task_dialog(w.hwnd, tr("title.installer"), tr("sent.heading", {v.report_reference}),
                                       tr("sent.body"), TD_INFORMATION_ICON, {{103, tr("dialog.open_discord")}});
        if (chosen == 103) {
            open_help(w);
        }
    } else if (v.report_state == ReportState::Failed) {
        const int chosen = task_dialog(w.hwnd, tr("title.installer"), tr("notsent.heading"),
                                       tr("notsent.body", {v.report_error}), TD_WARNING_ICON,
                                       {{102, tr("dialog.copy")}, {103, tr("dialog.open_discord")}});
        if (chosen == 102) {
            copy_details(w);
        } else if (chosen == 103) {
            open_help(w);
        }
    }
}

// Before a job that changes the game's files: the launcher or the game must
// not be running from that folder. Returns false to stop.
bool clear_the_way(Window& w)
{
    const std::vector<RunningProgram> programs = w.controller->programs_in_the_way();
    if (programs.empty()) {
        return true;
    }
    std::string names;
    for (const RunningProgram& program : programs) {
        if (names.find(program.name) == std::string::npos) {
            names += "\n  \xE2\x80\xA2  " + program.name;
        }
    }
    const int chosen = task_dialog(w.hwnd, tr("title.installer"), tr("open.heading"), tr("open.body", {names}),
                                   TD_WARNING_ICON, {{201, tr("open.close_them")}}, true, IDCLOSE);
    if (chosen != 201) {
        return false;
    }
    // Closing can take several seconds: done in the background while the
    // window keeps drawing (and ignores clicks meanwhile).
    ModalScope modal;
    const std::string dest = w.controller->destination();
    std::atomic<bool> finished{false};
    bool closed = false;
    std::thread worker([&]() {
        closed = close_programs(dest, programs);
        finished = true;
    });
    EnableWindow(w.hwnd, FALSE);
    HCURSOR old = SetCursor(LoadCursor(nullptr, IDC_WAIT));
    while (!finished) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);
    }
    worker.join();
    SetCursor(old);
    EnableWindow(w.hwnd, TRUE);
    if (!closed) {
        message_box(w.hwnd, tr("open.would_not_close"), MB_OK | MB_ICONWARNING);
        return false;
    }
    return true;
}

// Brings the window up to date with what the installer is doing.
void sync(Window& w, bool force)
{
    const unsigned long long version = w.controller->version();
    if (!force && version == w.shown_version && !w.view.busy) {
        return;
    }
    const bool changed = force || version != w.shown_version;
    w.shown_version = version;
    if (changed) {
        w.view = w.controller->view();
        // The folder box follows the view unless the player is typing in it.
        if (GetFocus() != w.path_edit) {
            wchar_t buffer[2048];
            GetWindowTextW(w.path_edit, buffer, 2048);
            const std::wstring wanted = widen(w.view.path);
            if (wanted != buffer) {
                SetWindowTextW(w.path_edit, wanted.c_str());
            }
        }
        const std::string last = w.view.log.empty() ? std::string() : w.view.log.back();
        if (w.view.log.size() != w.shown_log_lines || last != w.shown_log_last) {
            w.shown_log_lines = w.view.log.size();
            w.shown_log_last = last;
            std::string all;
            for (const std::string& line : w.view.log) {
                all += line + "\r\n";
            }
            SetWindowTextW(w.log_edit, widen(all).c_str());
            const int end = GetWindowTextLengthW(w.log_edit);
            SendMessageW(w.log_edit, EM_SETSEL, end, end);
            SendMessageW(w.log_edit, EM_SCROLLCARET, 0, 0);
        }
        place_controls(w);
        after_change(w);
    }
    InvalidateRect(w.hwnd, nullptr, FALSE);
}

// Shows what the installer has to say, one message at a time.
void show_messages(Window& w)
{
    if (w.showing_message || g_modal > 0) {
        return;
    }
    w.showing_message = true;
    bool close_after = false;
    for (const Message& m : w.controller->take_messages()) {
        if (m.offer_report) {
            // A failure: the first paragraph is the heading, and the player
            // can send or copy the details from right here.
            const size_t split = m.text.find("\n\n");
            const std::string heading = split == std::string::npos ? m.text : m.text.substr(0, split);
            const std::string body = split == std::string::npos ? std::string() : m.text.substr(split + 2);
            const int chosen = task_dialog(
                w.hwnd, m.title, heading, body, TD_ERROR_ICON,
                {{101, tr("dialog.send") + "\n" + tr("dialog.send_note")},
                 {102, tr("dialog.copy") + "\n" + tr("dialog.copy_note")},
                 {103, tr("dialog.open_discord")}});
            if (chosen == 101) {
                w.controller->send_report();
            } else if (chosen == 102) {
                copy_details(w);
            } else if (chosen == 103) {
                open_help(w);
            }
        } else if (m.question != 0) {
            // The background work asks something. Closing the question counts as
            // its last button but help: the careful answer.
            const size_t split = m.text.find("\n\n");
            const int chosen = task_dialog(w.hwnd, m.title, split == std::string::npos ? m.text : m.text.substr(0, split),
                                           split == std::string::npos ? std::string() : m.text.substr(split + 2), TD_INFORMATION_ICON, m.choices, false, m.safe);
            if (chosen == other_way::GetHelp) {
                open_help(w);
            }
            w.controller->answer(m.question, chosen);  // closed: IDCANCEL, which nobody takes for a yes
        } else {
            const PCWSTR icon = m.kind == Message::Error     ? TD_ERROR_ICON
                                : m.kind == Message::Warning ? TD_WARNING_ICON
                                                             : TD_INFORMATION_ICON;
            const size_t split = m.text.find("\n\n");
            task_dialog(w.hwnd, m.title, split == std::string::npos ? m.text : m.text.substr(0, split),
                        split == std::string::npos ? std::string() : m.text.substr(split + 2), icon, {});
        }
        close_after = close_after || m.close_after;
    }
    if (w.report_dialog_due) {
        w.report_dialog_due = false;
        report_dialog(w);
    }
    w.showing_message = false;
    if (close_after) {
        w.closing = true;
        DestroyWindow(w.hwnd);
    }
}

// Lets the player pick a folder.
void browse(Window& w)
{
    ModalScope modal;
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        return;
    }
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dialog->SetTitle(widen(tr("browse.title")).c_str());
    // Start at the nearest folder that exists.
    std::string start = w.view.path;
    while (!start.empty() && !dir_exists(start)) {
        const std::string parent = parent_path(start);
        if (parent == start) {
            break;
        }
        start = parent;
    }
    IShellItem* folder = nullptr;
    if (!start.empty() &&
        SUCCEEDED(SHCreateItemFromParsingName(widen(start).c_str(), nullptr, IID_PPV_ARGS(&folder)))) {
        dialog->SetFolder(folder);
        folder->Release();
    }
    if (SUCCEEDED(dialog->Show(w.hwnd))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                w.controller->folder_chosen(narrow(path));
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    dialog->Release();
    sync(w, true);
}

// The speed limit, from a small menu under the link. In megabits a second,
// the unit internet plans are sold in, so players can pick against theirs.
void choose_speed(Window& w)
{
    static const int choices[] = {0, 200, 100, 50, 20, 10, 5};
    HMENU menu = CreatePopupMenu();
    for (size_t i = 0; i < sizeof(choices) / sizeof(choices[0]); ++i) {
        const std::string label =
            choices[i] == 0 ? tr("speed.no_limit") : tr("speed.mbps", {std::to_string(choices[i])});
        AppendMenuW(menu, MF_STRING | (w.view.speed_limit_mbps == choices[i] ? MF_CHECKED : 0),
                    static_cast<UINT_PTR>(1000 + i), widen(label).c_str());
    }
    const Layout l = layout(w);
    POINT at = {l.speed_link.left, l.speed_link.bottom + w.px(4)};
    ClientToScreen(w.hwnd, &at);
    int chosen = 0;
    {
        ModalScope modal;
        chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_NONOTIFY, at.x, at.y, 0,
                                w.hwnd, nullptr);
    }
    DestroyMenu(menu);
    if (chosen >= 1000) {
        w.controller->set_speed_limit(choices[chosen - 1000]);
    }
}

// A newer installer has been fetched and checked: start it (it takes this
// one's place) and close.
void handle_relaunch(Window& w)
{
    const std::string path = w.view.relaunch_path;
    if (path.empty()) {
        return;
    }
    w.controller->relaunch_started();
    std::wstring line = L"\"" + widen(path) + L"\" --replace \"" + widen(exe_path()) + L"\" --parent " +
                        std::to_wstring(GetCurrentProcessId());
    if (w.options.uninstall) line += L" --uninstall";
    if (w.options.update) line += L" --update";
    if (w.options.then_play) line += L" --then-play";
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info = {};
    if (CreateProcessW(widen(path).c_str(), &line[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &info)) {
        CloseHandle(info.hThread);
        CloseHandle(info.hProcess);
        w.closing = true;
        DestroyWindow(w.hwnd);
        return;
    }
    ModalScope modal;
    message_box(w.hwnd, tr("installer.not_started"), MB_OK | MB_ICONWARNING);
}

// The language, from a menu of the ten, each in its own words. Switched in
// place, between jobs (never during one): the fonts are picked again and
// every sentence on screen is made again in the new language.
void choose_language_menu(Window& w)
{
    const auto list = languages();
    HMENU menu = CreatePopupMenu();
    for (size_t i = 0; i < list.size(); ++i) {
        AppendMenuW(menu, MF_STRING | (list[i].first == language() ? MF_CHECKED : 0), static_cast<UINT_PTR>(2000 + i),
                    widen(list[i].second).c_str());
    }
    const Layout l = layout(w);
    POINT at = {l.language_link.left, l.language_link.top - w.px(4)};
    ClientToScreen(w.hwnd, &at);
    int chosen = 0;
    {
        ModalScope modal;
        chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_BOTTOMALIGN | TPM_NONOTIFY, at.x, at.y, 0,
                                w.hwnd, nullptr);
    }
    DestroyMenu(menu);
    if (chosen < 2000 || static_cast<size_t>(chosen - 2000) >= list.size() || w.view.working) {
        return;
    }
    const std::string code = list[chosen - 2000].first;
    if (code == language()) {
        return;
    }
    choose_language(code);
    choose_faces(w);
    make_fonts(w);
    SetWindowTextW(w.hwnd, widen(tr("title.installer")).c_str());
    w.controller->language_changed();
    sync(w, true);
    InvalidateRect(w.hwnd, nullptr, FALSE);
}

void click(Window& w, Target target);

// Started by the launcher's Update button (--update): fetch a newer
// installer if there is one, run the update (or the file check), then open
// the launcher again (--then-play). Anything that needs the player (a
// failure, a question) stops the automatic part and leaves the window as usual.
void auto_step(Window& w)
{
    const View& v = w.view;
    if (!w.options.update || w.auto_done || !v.auto_update || !v.relaunch_path.empty()) {
        return;
    }
    if (w.auto_since == 0) {
        w.auto_since = now_seconds();
    }
    if (!v.info_ready || v.working || v.installer_downloading) {
        return;
    }
    if (!v.installer_update.empty() && !w.auto_installer_tried) {
        w.auto_installer_tried = true;
        w.controller->update_installer();
        return;
    }
    if (v.failed || v.check_failed) {
        w.auto_done = true;  // the player decides what next
        return;
    }
    if (v.finished || (v.up_to_date && !w.auto_started)) {
        w.auto_done = true;
        if (w.options.then_play && w.controller->play()) {
            w.closing = true;
            DestroyWindow(w.hwnd);
        }
        return;
    }
    if (v.update_ready && !w.auto_started) {
        // The launcher closes itself after starting this; give it a moment
        // to finish before its files are changed.
        if (!w.controller->programs_in_the_way().empty() && now_seconds() - w.auto_since < 10) {
            return;
        }
        w.auto_started = true;
        click(w, Primary);
    }
}

// Started by the launcher's Check and fix files button (--repair, 22 Dec
// 2026, the owner): once the installer knows the game folder, the file check
// starts by itself, then the launcher opens again (--then-play). A folder
// with no game, a failure or a question leaves the window as usual.
void auto_repair_step(Window& w)
{
    const View& v = w.view;
    if (!w.options.repair || w.repair_done || !v.relaunch_path.empty()) {
        return;
    }
    if (w.auto_since == 0) {
        w.auto_since = now_seconds();
    }
    if (!v.info_ready || v.working || v.installer_downloading) {
        return;
    }
    if (!w.repair_started) {
        if (!v.show_update_panel) {
            w.repair_done = true;  // no game installed here: the player picks
            return;
        }
        // The launcher closes itself after starting this; give it a moment
        // to finish before its files are checked.
        if (!w.controller->programs_in_the_way().empty() && now_seconds() - w.auto_since < 10) {
            return;
        }
        w.repair_started = true;
        if (clear_the_way(w)) {
            w.controller->check_files();
        } else {
            w.repair_done = true;
        }
        return;
    }
    if (v.failed || v.check_failed) {
        w.repair_done = true;
        return;
    }
    if (v.finished) {
        w.repair_done = true;
        if (w.options.then_play && w.controller->play()) {
            w.closing = true;
            DestroyWindow(w.hwnd);
        }
    }
}

// What happens when a button is pressed.
void click(Window& w, Target target)
{
    if (g_modal > 0) {
        return;
    }
    Controller& c = *w.controller;
    switch (target) {
    case Primary:
        // A folder typed but not yet confirmed counts.
        if (GetFocus() == w.path_edit) {
            wchar_t buffer[2048];
            GetWindowTextW(w.path_edit, buffer, 2048);
            c.path_edited(narrow(buffer));
            sync(w, true);
        }
        if (!w.view.finished && !clear_the_way(w)) {
            break;
        }
        if (c.primary()) {
            ShowWindow(w.hwnd, SW_HIDE);
            SetTimer(w.hwnd, kCloseTimer, 600, nullptr);
        }
        break;
    case Uninstall: {
        std::string question;
        if (clear_the_way(w) && c.uninstall_request(question)) {
            const size_t split = question.find("\n\n");
            if (task_dialog(w.hwnd, tr("title.uninstaller"), question.substr(0, split),
                            split == std::string::npos ? std::string() : question.substr(split + 2), TD_WARNING_ICON,
                            {{301, tr("uninstall.remove")}}, true, IDCLOSE) == 301) {
                c.uninstall_confirmed();
            }
        }
        break;
    }
    case Reinstall: c.reinstall(); break;
    case Browse: browse(w); break;
    case CheckShortcut: c.set_shortcut(!c.shortcut()); break;
    case CheckPrereq: c.set_prerequisites(!c.prerequisites_on()); break;
    case DetailsLink: c.toggle_log(); break;
    case CopyLink: copy_details(w); break;
    case SendLink: c.send_report(); break;
    case HelpLink:
    case RailHelp: open_help(w); break;
    case Pause: c.pause(); break;
    case SpeedLink: choose_speed(w); break;
    case CheckFilesLink:
        if (clear_the_way(w)) {
            c.check_files();
        }
        break;
    case InstallerUpdateLink: c.update_installer(); break;
    case LanguageLink: choose_language_menu(w); break;
    default: break;
    }
    sync(w, true);
    show_messages(w);
}

// ---------------------------------------------------------------------------
// Size and scaling
// ---------------------------------------------------------------------------
UINT window_dpi(HWND hwnd)
{
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    static const auto fn = reinterpret_cast<GetDpiForWindowFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow")));
    if (fn && hwnd) {
        const UINT dpi = fn(hwnd);
        if (dpi) {
            return dpi;
        }
    }
    HDC dc = GetDC(nullptr);
    const int dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(nullptr, dc);
    return dpi > 0 ? static_cast<UINT>(dpi) : 96;
}

const DWORD kStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;

void outer_size(UINT dpi, int client_w, int client_h, int& out_w, int& out_h)
{
    RECT r = {0, 0, client_w, client_h};
    using AdjustFn = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
    static const auto fn = reinterpret_cast<AdjustFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "AdjustWindowRectExForDpi")));
    if (fn) {
        fn(&r, kStyle, FALSE, 0, dpi);
    } else {
        AdjustWindowRectEx(&r, kStyle, FALSE, 0);
    }
    out_w = r.right - r.left;
    out_h = r.bottom - r.top;
}

// Picks the scale for this screen: the Windows setting, made smaller if the
// window would not fit above the taskbar (1366 x 768 at 125%, for example).
void fit_to_screen(Window& w, const RECT* suggested)
{
    w.dpi = window_dpi(w.hwnd);
    HMONITOR monitor = MonitorFromWindow(w.hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    GetMonitorInfoW(monitor, &info);
    const RECT area = info.rcWork;
    const int area_w = area.right - area.left, area_h = area.bottom - area.top;
    double scale = w.dpi / 96.0;
    int frame_w = 0, frame_h = 0;
    outer_size(w.dpi, 0, 0, frame_w, frame_h);
    const double fit = std::min((area_w - frame_w - 8) / static_cast<double>(kWidth),
                                (area_h - frame_h - 8) / static_cast<double>(kHeight));
    scale = std::max(0.6, std::min(scale, fit));
    w.scale = scale;
    w.backdrop_scaled.reset();
    make_fonts(w);
    int outer_w = 0, outer_h = 0;
    outer_size(w.dpi, w.px(kWidth), w.px(kHeight), outer_w, outer_h);
    int x, y;
    if (suggested) {
        x = suggested->left;
        y = suggested->top;
    } else {
        x = area.left + std::max(0, (area_w - outer_w) / 2);
        y = area.top + std::max(0, (area_h - outer_h) / 3);
    }
    if (!suggested) {
        // Moving to a screen with other scaling: Windows' suggested place is
        // used as it is, so the window does not jump while being dragged.
        x = std::max(static_cast<int>(area.left), std::min(x, static_cast<int>(area.right) - outer_w));
        y = std::max(static_cast<int>(area.top), std::min(y, static_cast<int>(area.bottom) - outer_h));
    }
    SetWindowPos(w.hwnd, nullptr, x, y, outer_w, outer_h, SWP_NOZORDER | SWP_NOACTIVATE);
    place_controls(w);
}

void dark_title_bar(HWND hwnd)
{
    BOOL dark = TRUE;
    // 20 = DWMWA_USE_IMMERSIVE_DARK_MODE (19 on early Windows 10 builds).
    if (FAILED(DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark)))) {
        DwmSetWindowAttribute(hwnd, 19, &dark, sizeof(dark));
    }
    // 35 = DWMWA_CAPTION_COLOR (Windows 11): the launcher's background.
    COLORREF caption = cref(kBg);
    DwmSetWindowAttribute(hwnd, 35, &caption, sizeof(caption));
}

// ---------------------------------------------------------------------------
// Messages
// ---------------------------------------------------------------------------
LRESULT CALLBACK edit_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_KEYDOWN && wparam == VK_RETURN && g_window) {
        wchar_t buffer[2048];
        GetWindowTextW(hwnd, buffer, 2048);
        g_window->controller->path_edited(narrow(buffer));
        sync(*g_window, true);
        return 0;
    }
    if (message == WM_CHAR && (wparam == L'\r' || wparam == L'\n')) {
        return 0;  // no beep
    }
    return CallWindowProcW(g_edit_proc, hwnd, message, wparam, lparam);
}

// Every message from Windows to the window comes in here.
LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    Window* w = g_window;
    switch (message) {
    case WM_CREATE: {
        w->hwnd = hwnd;
        dark_title_bar(hwnd);
        w->input_brush = CreateSolidBrush(cref(kInputBg));
        w->log_brush = CreateSolidBrush(cref(kBgSecondary));
        w->path_edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP, 0, 0, 10, 10,
                                       hwnd, reinterpret_cast<HMENU>(101), nullptr, nullptr);
        g_edit_proc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(w->path_edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(edit_proc)));
        w->log_edit = CreateWindowExW(0, L"EDIT", L"",
                                      WS_CHILD | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL, 0, 0, 10,
                                      10, hwnd, reinterpret_cast<HMENU>(102), nullptr, nullptr);
        SetWindowTheme(w->log_edit, L"DarkMode_Explorer", nullptr);
        SendMessageW(w->log_edit, EM_SETLIMITTEXT, 0, 0);
        fit_to_screen(*w, nullptr);
        sync(*w, true);
        SetTimer(hwnd, kTimer, 50, nullptr);
        // The installer runs as administrator, so Explorer's "taskbar button
        // is ready" message has to be let through explicitly.
        ChangeWindowMessageFilterEx(hwnd, w->taskbar_created, MSGFLT_ALLOW, nullptr);
        if (w->options.uninstall) {
            PostMessageW(hwnd, WM_APP + 1, 0, 0);
        }
        return 0;
    }
    case WM_APP + 1:
        // Started from Apps and features: straight to the uninstall question.
        sync(*w, true);
        if (w->view.show_uninstall) {
            click(*w, Uninstall);
        }
        return 0;
    case WM_DPICHANGED:
        fit_to_screen(*w, reinterpret_cast<RECT*>(lparam));
        sync(*w, true);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        paint(*w, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wparam);
        const bool log = reinterpret_cast<HWND>(lparam) == w->log_edit;
        const bool enabled = IsWindowEnabled(reinterpret_cast<HWND>(lparam));
        SetTextColor(dc, cref(log ? kTextSecondary : (enabled ? kText : kMuted)));
        SetBkColor(dc, cref(log ? kBgSecondary : kInputBg));
        return reinterpret_cast<LRESULT>(log ? w->log_brush : w->input_brush);
    }
    case WM_COMMAND:
        if (LOWORD(wparam) == 101 && HIWORD(wparam) == EN_KILLFOCUS) {
            wchar_t buffer[2048];
            GetWindowTextW(w->path_edit, buffer, 2048);
            w->controller->path_edited(narrow(buffer));
            sync(*w, true);
        }
        return 0;
    case WM_TIMER:
        if (wparam == kCloseTimer) {
            KillTimer(hwnd, kCloseTimer);
            w->closing = true;
            DestroyWindow(hwnd);
            return 0;
        }
        sync(*w, false);
        show_messages(*w);
        if (g_modal == 0 && !w->closing) {
            handle_relaunch(*w);
        }
        if (g_modal == 0 && !w->closing) {
            auto_step(*w);
            auto_repair_step(*w);
        }
        return 0;
    case WM_MOUSEMOVE: {
        if (!w->tracking) {
            TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&track);
            w->tracking = true;
        }
        const Target target = hit(*w, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
        if (target != w->hover) {
            w->hover = target;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        w->tracking = false;
        if (w->hover != None) {
            w->hover = None;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT && w->hover != None) {
            SetCursor(LoadCursor(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN:
        SetFocus(hwnd);  // takes focus from the folder box, which confirms it
        w->pressed = hit(*w, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
        if (w->pressed != None) {
            SetCapture(hwnd);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        const Target pressed = w->pressed;
        w->pressed = None;
        ReleaseCapture();
        const Target target = hit(*w, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
        InvalidateRect(hwnd, nullptr, FALSE);
        if (pressed != None && pressed == target) {
            click(*w, target);
        }
        return 0;
    }
    case WM_KEYDOWN:
        if (wparam == VK_RETURN) {
            click(*w, Primary);
            return 0;
        }
        break;
    case WM_CLOSE:
        if (w->controller->busy() && !w->closing) {
            ModalScope modal;
            const int answer = message_box(hwnd, tr("close.question"), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
            if (answer != IDYES) {
                return 0;
            }
        }
        w->closing = true;
        w->controller->closing();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, kTimer);
        PostQuitMessage(0);
        return 0;
    default:
        if (message == w->taskbar_created && w->taskbar_created != 0) {
            if (!w->taskbar) {
                ITaskbarList3* list = nullptr;
                if (SUCCEEDED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&list)))) {
                    if (SUCCEEDED(list->HrInit())) {
                        w->taskbar = list;
                    } else {
                        list->Release();
                    }
                }
            }
            after_change(*w);
            return 0;
        }
        break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

}  // namespace

// Shows the installer window until it closes. Returns the exit code. options:
// how the installer was started (--uninstall from Apps and features, --update
// and --then-play from the launcher).
int run_window(HINSTANCE instance, Controller& controller, const StartOptions& options)
{
    Window window;
    window.controller = &controller;
    window.options = options;
    window.taskbar_created = RegisterWindowMessageW(L"TaskbarButtonCreated");
    g_window = &window;
    load_brand_fonts(window);
    choose_faces(window);
    window.backdrop = load_png(IDR_PNG_BACKDROP);
    window.mark = load_png(IDR_PNG_MARK_96);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
    wc.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    wc.lpszClassName = kClassName;
    wc.hbrBackground = nullptr;
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, kClassName, widen(tr("title.installer")).c_str(), kStyle, CW_USEDEFAULT, CW_USEDEFAULT,
                                kWidth, kHeight, nullptr, nullptr, instance, nullptr);
    if (!hwnd) {
        return 1;
    }
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    SetForegroundWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_TAB) {
            // Tab moves between the folder box and the window.
            SetFocus(GetFocus() == window.path_edit ? hwnd : window.path_edit);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (window.taskbar) {
        window.taskbar->Release();
        window.taskbar = nullptr;
    }
    SetThreadExecutionState(ES_CONTINUOUS);
    window.fonts.destroy();
    if (window.input_brush) DeleteObject(window.input_brush);
    if (window.log_brush) DeleteObject(window.log_brush);
    window.backdrop_scaled.reset();
    window.backdrop.reset();
    window.mark.reset();
    g_window = nullptr;
    return 0;
}

}  // namespace csi
