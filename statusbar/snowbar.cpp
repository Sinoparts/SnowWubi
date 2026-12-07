// 雪翼五笔 · 桌面状态栏 v1.2（纯 Win32，无 Python / .NET 依赖）
//
// 一条悬浮小条，显示：品牌 | 输入模式 | 中英 | 全半角 | 词库入口。
// 点击段或右键菜单直接改写 %APPDATA%\SnowWubi\engine_state.json，
// 输入法本体下一次按键就读到——这是「状态栏开关立刻生效」的实现方式。
//
// 配置文件分工：
//   engine_state.json —— 输入配置（common/snow_config.h，与输入法共用）
//   statusbar.json    —— 状态栏自身外观（皮肤 / 位置 / 可见 / 显示哪些段）
//
// 全局快捷键由状态栏进程用 RegisterHotKey 注册，不经过输入法按键通路，
// 因此绝不会吞掉 Ctrl+C / Ctrl+V 等应用快捷键；注册失败会明确提示冲突。
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include "snow_config.h"
#include "snow_user.h"
#include "snow_version.h"
#include "snowdict.h"

// ------------------------------------------------------------------ 皮肤
struct Skin {
    const wchar_t* id;
    const wchar_t* name;
    COLORREF bg, fg, brandBg, brandFg, border, accent;
};

static const Skin kSkins[] = {
    {L"jidian", L"极点经典", RGB(0xE8, 0xE8, 0xE8), RGB(0x20, 0x20, 0x20),
     RGB(0x1F, 0x5F, 0x9F), RGB(0xFF, 0xFF, 0xFF), RGB(0xA0, 0xA0, 0xA0),
     RGB(0x1F, 0x5F, 0x9F)},
    {L"grass", L"草绿", RGB(0xF2, 0xF8, 0xE8), RGB(0x2B, 0x3B, 0x1C),
     RGB(0x6B, 0x8E, 0x23), RGB(0xFF, 0xFF, 0xFF), RGB(0xC3, 0xD6, 0x9A),
     RGB(0x4E, 0x7D, 0x1B)},
    {L"sky", L"天蓝", RGB(0xE9, 0xF5, 0xFC), RGB(0x1A, 0x3A, 0x4E),
     RGB(0x2E, 0x9F, 0xDE), RGB(0xFF, 0xFF, 0xFF), RGB(0xAE, 0xD7, 0xEE),
     RGB(0x17, 0x7E, 0xB4)},
    {L"jipin_blue", L"极品蓝色", RGB(0x2B, 0x57, 0x9A), RGB(0xFF, 0xFF, 0xFF),
     RGB(0x1B, 0x3E, 0x72), RGB(0xF0, 0xC0, 0x50), RGB(0x16, 0x33, 0x5E),
     RGB(0xF0, 0xC0, 0x50)},
    {L"modern_white", L"现代简约白", RGB(0xFA, 0xFA, 0xFA), RGB(0x33, 0x33, 0x33),
     RGB(0x2D, 0x8C, 0x76), RGB(0xFF, 0xFF, 0xFF), RGB(0xDD, 0xDD, 0xDD),
     RGB(0x2D, 0x8C, 0x76)},
    {L"night", L"夜间深色", RGB(0x25, 0x25, 0x28), RGB(0xDE, 0xDE, 0xDE),
     RGB(0x12, 0x12, 0x14), RGB(0x7F, 0xC8, 0xFF), RGB(0x3A, 0x3A, 0x3E),
     RGB(0x7F, 0xC8, 0xFF)},
};
static const int kSkinCount = (int)(sizeof(kSkins) / sizeof(kSkins[0]));

// ------------------------------------------------------------------ 常量
static const wchar_t* kClass = L"SnowWubiStatusBar";
static const wchar_t* kMutex = L"SnowWubiStatusBarSingle";
static const int W_BASE = 196;
static const int H_BASE = 26;
static const int FONT_PT = 9;
static const UINT_PTR kTimerWatch = 1;
static const UINT WM_TRAY = WM_APP + 1;
static const UINT WM_SHOW_DICT = WM_APP + 2;
static const UINT WM_SHOW_HOTKEYS = WM_APP + 3;
static const int kHotkeyIdBase = 700;
static const int kHotkeyIdChinese = 750;   // v1.3：Ctrl+空格切中英（内建，不可配置）

static const int kMenuSkinBase  = 300;   // 300..305
static const int kMenuHide        = 201;
static const int kMenuFeedback    = 204;
static const int kMenuCheckUpdate = 205;
static const int kMenuExit        = 203;

static const int kMenuModeBase   = 400;  // 五笔 / ABC拼音 / 五笔+拼音
static const int kMenuPunctFull  = 410;
static const int kMenuPunctHalf  = 411;
static const int kMenuFullShape  = 412;
static const int kMenuDict       = 420;
static const int kMenuNewWord    = 421;
static const int kMenuHotkeys    = 422;
static const int kMenuAdvAutoPy  = 430;
static const int kMenuAdvFreq    = 431;
static const int kMenuAdvFour    = 432;
static const int kMenuPageBase   = 440;  // 441..449 = 每页 1..9 个
static const int kMenuShiftBase  = 450;  // 左 / 右 / 左右 / 关闭
static const int kMenuClearFreq  = 460;
static const int kMenuCompact    = 462;

// ------------------------------------------------------------------ 工具
static std::wstring AppDataDir() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
    std::wstring dir = (n && n < MAX_PATH) ? buf : L".";
    dir += L"\\SnowWubi";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

static std::wstring ReadFileUtf8(const std::wstring& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return L"";
    LARGE_INTEGER li{};
    GetFileSizeEx(f, &li);
    std::string raw((size_t)li.QuadPart, '\0');
    DWORD read = 0;
    if (!raw.empty()) ReadFile(f, raw.data(), (DWORD)raw.size(), &read, nullptr);
    CloseHandle(f);
    raw.resize(read);
    if (raw.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, raw.c_str(), (int)raw.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, raw.c_str(), (int)raw.size(), w.data(), n);
    return w;
}

static bool WriteFileUtf8(const std::wstring& path, const std::wstring& text) {
    int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string u(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), u.data(), n, nullptr, nullptr);
    std::wstring tmp = path + L".tmp";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    BOOL ok = WriteFile(f, u.data(), (DWORD)u.size(), &w, nullptr);
    CloseHandle(f);
    if (!ok) { DeleteFileW(tmp.c_str()); return false; }
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

static std::wstring JsonStr(const std::wstring& json, const wchar_t* key) {
    std::wstring pat = std::wstring(L"\"") + key + L"\"";
    size_t p = json.find(pat);
    if (p == std::wstring::npos) return L"";
    p = json.find(L'"', json.find(L':', p + pat.size()));
    if (p == std::wstring::npos) return L"";
    size_t e = json.find(L'"', p + 1);
    if (e == std::wstring::npos) return L"";
    return json.substr(p + 1, e - p - 1);
}

static int JsonInt(const std::wstring& json, const wchar_t* key, int fallback) {
    std::wstring pat = std::wstring(L"\"") + key + L"\"";
    size_t p = json.find(pat);
    if (p == std::wstring::npos) return fallback;
    p = json.find(L':', p + pat.size());
    if (p == std::wstring::npos) return fallback;
    ++p;
    while (p < json.size() && (json[p] == L' ' || json[p] == L'\t' || json[p] == L'\n' ||
                               json[p] == L'\r')) ++p;
    bool neg = false;
    if (p < json.size() && json[p] == L'-') { neg = true; ++p; }
    int v = 0;
    bool any = false;
    while (p < json.size() && json[p] >= L'0' && json[p] <= L'9') {
        v = v * 10 + (json[p] - L'0');
        ++p;
        any = true;
    }
    if (!any) return fallback;
    return neg ? -v : v;
}

static void BarLog(const std::wstring& text) {
    static int on = -1;
    if (on < 0) on = GetFileAttributesW((AppDataDir() + L"\\bar.debug").c_str()) != INVALID_FILE_ATTRIBUTES;
    if (!on) return;
    int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string u(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), u.data(), n, nullptr, nullptr);
    HANDLE f = CreateFileW((AppDataDir() + L"\\bar.log").c_str(), FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD w = 0;
    WriteFile(f, u.data(), (DWORD)u.size(), &w, nullptr);
    CloseHandle(f);
}

static FILETIME FileStamp(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return FILETIME{};
    return fad.ftLastWriteTime;
}

static bool SameStamp(const FILETIME& a, const FILETIME& b) {
    return a.dwLowDateTime == b.dwLowDateTime && a.dwHighDateTime == b.dwHighDateTime;
}

// ------------------------------------------------------------------ 状态栏
struct Seg {
    const wchar_t* key;
    std::wstring text;
    int x, w;
};

class StatusBar {
public:
    int Init(HINSTANCE hinst);
    int Run();
    HWND hwnd() const { return hwnd_; }

private:
    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT Handle(UINT, WPARAM, LPARAM);

    void LoadConfig();
    void SaveConfig();
    void Watch();

    void Layout();
    std::vector<Seg> Segments();
    void Paint(HDC dc, const RECT& rc);
    void Repaint() { if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE); }
    int HitTest(int x);

    void OnClick(int x);
    void OnDragStart();
    void OnDragMove();
    void OnDragEnd();
    void ShowTrayMenu();
    void OnMenu(int cmd);
    void ToggleVisible(bool show);
    void UpdateTray(bool add);
    void OpenFeedback();
    void CheckUpdate();

    void CycleMode();
    void ShowDict(bool focusNew);
    void ShowHotkeys();
    void RegisterHotkeys();
    void OnHotkey(int action);

    HWND hwnd_ = nullptr;
    HINSTANCE hinst_ = nullptr;
    HICON icon_ = nullptr;
    bool iconAdded_ = false;

    int skin_ = 0;
    int x_ = INT_MIN, y_ = INT_MIN;
    bool visible_ = true;
    bool showPunct_ = true;
    bool showDict_ = true;
    bool compact_ = true;     // v1.3：默认精简面板，只保留模式 / 中英 / 展开按钮

    int scale_ = 1;
    int width_ = 0, height_ = 0;

    bool dragging_ = false;
    bool moved_ = false;
    POINT dragFrom_{};
    POINT winFrom_{};

    std::wstring cfgPath_;
    snow::ConfigFile cfg_;
    snow::Config last_;
    FILETIME cfgStamp_{};
};

static HICON MakeIcon(int size) {
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, size, size);
    HGDIOBJ old = SelectObject(dc, bmp);

    RECT rc{0, 0, size, size};
    HBRUSH bg = CreateSolidBrush(RGB(0x1F, 0x5F, 0x9F));
    FillRect(dc, &rc, bg);
    DeleteObject(bg);

    HFONT f = CreateFontW(-size * 3 / 4, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET,
                          0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
    HGDIOBJ of = SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    DrawTextW(dc, L"雪", -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, of);
    DeleteObject(f);

    HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
    SelectObject(dc, old);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);

    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmColor = bmp;
    ii.hbmMask = mask;
    HICON ic = CreateIconIndirect(&ii);
    DeleteObject(bmp);
    DeleteObject(mask);
    return ic;
}

int StatusBar::Init(HINSTANCE hinst) {
    hinst_ = hinst;
    cfgPath_ = AppDataDir() + L"\\statusbar.json";
    cfg_.Init(AppDataDir());
    last_ = cfg_.Get();

    HDC screen = GetDC(nullptr);
    scale_ = GetDeviceCaps(screen, LOGPIXELSY) * 100 / 96;
    ReleaseDC(nullptr, screen);
    if (scale_ < 50) scale_ = 100;

    LoadConfig();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return 0;

    Layout();
    MONITORINFO mi{sizeof(mi)};
    HMONITOR mon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    GetMonitorInfoW(mon, &mi);
    int x = (x_ == INT_MIN) ? mi.rcWork.right - width_ - 12 : x_;
    int y = (y_ == INT_MIN) ? mi.rcWork.bottom - height_ - 12 : y_;
    if (x + width_ > mi.rcWork.right) x = mi.rcWork.right - width_;
    if (y + height_ > mi.rcWork.bottom) y = mi.rcWork.bottom - height_;
    if (x < mi.rcWork.left) x = mi.rcWork.left;
    if (y < mi.rcWork.top) y = mi.rcWork.top;

    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
                            kClass, L"雪翼状态栏", WS_POPUP,
                            x, y, width_, height_, nullptr, nullptr, hinst, this);
    if (!hwnd_) return -1;

    SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    icon_ = MakeIcon(GetSystemMetrics(SM_CXSMICON));
    UpdateTray(true);
    if (visible_) {
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        Repaint();
    }
    RegisterHotkeys();
    SetTimer(hwnd_, kTimerWatch, 900, nullptr);
    return 1;
}

void StatusBar::LoadConfig() {
    cfgStamp_ = FileStamp(cfgPath_);
    const std::wstring json = ReadFileUtf8(cfgPath_);
    if (json.empty()) return;

    const std::wstring id = JsonStr(json, L"skin");
    for (int i = 0; i < kSkinCount; ++i) {
        if (id == kSkins[i].id) { skin_ = i; break; }
    }
    x_ = JsonInt(json, L"x", INT_MIN);
    y_ = JsonInt(json, L"y", INT_MIN);
    visible_ = JsonInt(json, L"visible", 1) != 0;
    showPunct_ = JsonInt(json, L"show_punct", 1) != 0;
    // 旧版字段 show_trad 沿用为「显示词库入口」的默认值，避免升级后段消失
    showDict_ = JsonInt(json, L"show_dict", JsonInt(json, L"show_trad", 1)) != 0;
    compact_  = JsonInt(json, L"compact", 1) != 0;
}

void StatusBar::SaveConfig() {
    std::wstring j = L"{\n  \"skin\": \"";
    j += kSkins[skin_].id;
    j += L"\",\n  \"x\": ";
    j += std::to_wstring(x_ == INT_MIN ? 0 : x_);
    j += L",\n  \"y\": ";
    j += std::to_wstring(y_ == INT_MIN ? 0 : y_);
    j += L",\n  \"visible\": ";
    j += visible_ ? L"true" : L"false";
    j += L",\n  \"show_punct\": ";
    j += showPunct_ ? L"true" : L"false";
    j += L",\n  \"show_dict\": ";
    j += showDict_ ? L"true" : L"false";
    j += L",\n  \"compact\": ";
    j += compact_ ? L"true" : L"false";
    j += L"\n}\n";
    WriteFileUtf8(cfgPath_, j);
    cfgStamp_ = FileStamp(cfgPath_);
}

void StatusBar::Watch() {
    FILETIME cs = FileStamp(cfgPath_);
    if (!SameStamp(cs, cfgStamp_)) {
        cfgStamp_ = cs;
        const std::wstring json = ReadFileUtf8(cfgPath_);
        const std::wstring id = JsonStr(json, L"skin");
        for (int i = 0; i < kSkinCount; ++i) {
            if (id == kSkins[i].id && i != skin_) { skin_ = i; Repaint(); }
        }
    }
    // 外部（输入法 / 设置中心）改了配置：重绘，热键变了则重新注册
    const snow::Config now = cfg_.Get();
    if (memcmp(&now, &last_, sizeof(snow::Config)) != 0) {
        const bool hkChanged = memcmp(now.hotkeys, last_.hotkeys, sizeof(now.hotkeys)) != 0;
        last_ = now;
        Repaint();
        if (hkChanged) RegisterHotkeys();
    }
}

void StatusBar::Layout() {
    // v1.3：宽度按当前段实时计算，精简面板不再占一整条 196px
    int w = 0;
    for (const auto& s : Segments()) w += s.w;
    width_ = (w > 0 ? w : W_BASE) + 4;
    height_ = H_BASE * scale_ / 100;
}

std::vector<Seg> StatusBar::Segments() {
    const snow::Config& c = cfg_.Get();
    struct Def { const wchar_t* key; std::wstring text; int w; };
    std::vector<Def> defs;
    if (compact_) {
        defs.push_back({L"mode", snow::ShortModeName(c.mode), 52});
        defs.push_back({L"cn", c.chinese ? L"中" : L"英", 26});
        defs.push_back({L"mini", L"▾", 22});
    } else {
        defs.push_back({L"brand", L"雪翼", 42});
        defs.push_back({L"mode", snow::ModeName(c.mode), 66});
        defs.push_back({L"cn", c.chinese ? L"中" : L"英", 26});
        if (showPunct_) defs.push_back({L"punct", c.fullpunct ? L"全" : L"半", 26});
        if (showDict_) defs.push_back({L"dict", L"词库", 34});
        defs.push_back({L"mini", L"▴", 22});
    }

    std::vector<Seg> out;
    int lx = 0;
    for (auto& d : defs) {
        out.push_back({d.key, d.text, lx * scale_ / 100, d.w * scale_ / 100});
        lx += d.w;
    }
    return out;
}

void StatusBar::Paint(HDC dc, const RECT& rc) {
    const Skin& sk = kSkins[skin_];

    HBRUSH bg = CreateSolidBrush(sk.bg);
    FillRect(dc, &rc, bg);
    DeleteObject(bg);
    SetBkMode(dc, TRANSPARENT);

    const int fontPx = FONT_PT * scale_ / 100;
    HFONT font = CreateFontW(-fontPx, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                             0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
    HFONT bold = CreateFontW(-fontPx, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET,
                             0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");

    for (const auto& s : Segments()) {
        RECT r{s.x, 0, s.x + s.w, rc.bottom};
        COLORREF color = sk.fg;
        HFONT f = font;
        if (wcscmp(s.key, L"brand") == 0) {
            HBRUSH b = CreateSolidBrush(sk.brandBg);
            FillRect(dc, &r, b);
            DeleteObject(b);
            color = sk.brandFg;
            f = bold;
        } else if (wcscmp(s.key, L"mode") == 0) {
            color = sk.accent;
            f = bold;
        } else if (wcscmp(s.key, L"dict") == 0 || wcscmp(s.key, L"mini") == 0) {
            color = sk.accent;
        }
        SetTextColor(dc, color);
        HGDIOBJ old = SelectObject(dc, f);
        DrawTextW(dc, s.text.c_str(), -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, old);
    }

    const int bh = (std::max)(2, scale_ * 3 / 200 + 1);
    RECT line{0, rc.bottom - bh, rc.right, rc.bottom};
    HBRUSH lb = CreateSolidBrush(sk.border);
    FillRect(dc, &line, lb);
    DeleteObject(lb);

    DeleteObject(font);
    DeleteObject(bold);
}

int StatusBar::HitTest(int x) {
    const auto segs = Segments();
    for (size_t i = 0; i < segs.size(); ++i) {
        if (x >= segs[i].x && x < segs[i].x + segs[i].w) return (int)i;
    }
    return -1;
}

void StatusBar::CycleMode() {
    cfg_.Modify([](snow::Config& c) {
        c.mode = snow::NextMode(c.mode);
    });
    last_ = cfg_.Get();
    Repaint();
}

void StatusBar::ShowDict(bool focusNew) {
    ShowDictManager(hinst_, hwnd_, AppDataDir(), focusNew);
}

void StatusBar::ShowHotkeys() {
    ShowHotkeyDialog(hinst_, hwnd_, &cfg_, [this]() { RegisterHotkeys(); });
    last_ = cfg_.Get();
    Repaint();
}

void StatusBar::RegisterHotkeys() {
    if (!hwnd_) return;
    for (int i = 0; i < snow::kHkCount; ++i)
        UnregisterHotKey(hwnd_, kHotkeyIdBase + i);
    // Ctrl+空格由系统级 IME 热键优先消费，TSF 回调常常收不到；
    // 用状态栏的全局热键兜底，注册失败也不打扰用户（其它输入法可能已占用）。
    UnregisterHotKey(hwnd_, kHotkeyIdChinese);
    const BOOL ctrlSpaceOk = RegisterHotKey(hwnd_, kHotkeyIdChinese,
                                            MOD_CONTROL, VK_SPACE);
    (void)ctrlSpaceOk;

    const snow::Config& c = cfg_.Get();
    std::wstring failed;
    int n = 0;
    for (int i = 0; i < snow::kHkCount; ++i) {
        const int p = c.hotkeys[i];
        if (p <= 0 || p >= snow::kHotkeyPresetCount) continue;
        const snow::HotkeyPreset& hp = snow::kHotkeyPresets[p];
        if (!RegisterHotKey(hwnd_, kHotkeyIdBase + i, hp.mods, hp.vk)) {
            failed += hp.name;
            failed += L" ";
            ++n;
        }
    }
    if (n) {
        MessageBoxW(nullptr,
            (std::wstring(L"以下快捷键已被其它程序占用，未生效：\n") + failed +
             L"\n\n请在「快捷键设置」里换一个组合。\n"
             L"v1.3 预设全部是两键组合且只用标点键；默认不启用任何自定义快捷键，"
             L"不会占用 Ctrl+C / Ctrl+V 等常用组合。")
                .c_str(),
            L"雪翼五笔 · 快捷键冲突", MB_OK | MB_ICONWARNING | MB_TOPMOST);
    }
}

void StatusBar::OnHotkey(int action) {
    switch (action) {
        case snow::kHkMode:
            CycleMode();
            break;
        case snow::kHkDict:
            ShowDict(false);
            break;
        case snow::kHkPunct:
            cfg_.Modify([](snow::Config& c) { c.fullpunct = !c.fullpunct; });
            last_ = cfg_.Get();
            Repaint();
            break;
        case snow::kHkChinese:
            cfg_.Modify([](snow::Config& c) { c.chinese = !c.chinese; });
            last_ = cfg_.Get();
            Repaint();
            break;
        default:
            break;
    }
}

void StatusBar::OnClick(int x) {
    const auto segs = Segments();
    const int idx = HitTest(x);
    if (idx < 0 || idx >= (int)segs.size()) return;
    const std::wstring key = segs[idx].key;

    if (key == L"cn") {
        cfg_.Modify([](snow::Config& c) { c.chinese = !c.chinese; });
        last_ = cfg_.Get();
    } else if (key == L"punct") {
        cfg_.Modify([](snow::Config& c) { c.fullpunct = !c.fullpunct; });
        last_ = cfg_.Get();
    } else if (key == L"mode") {
        CycleMode();
    } else if (key == L"dict") {
        ShowDict(false);
    } else if (key == L"mini") {
        compact_ = !compact_;
        SaveConfig();
        Layout();
    } else if (key == L"brand") {
        wchar_t exe[MAX_PATH]{};
        GetModuleFileNameW(hinst_, exe, MAX_PATH);
        std::wstring dir(exe);
        dir = dir.substr(0, dir.find_last_of(L'\\'));
        const std::wstring gui = dir + L"\\SnowWubiGUI.exe";
        if (GetFileAttributesW(gui.c_str()) != INVALID_FILE_ATTRIBUTES) {
            ShellExecuteW(nullptr, L"open", gui.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL);
        } else {
            ShowDict(false);      // 没有设置中心时，品牌段直接打开词库管理
        }
    }
    Repaint();
}

void StatusBar::OnDragStart() {
    dragging_ = true;
    moved_ = false;
    POINT pt{};
    GetCursorPos(&pt);
    dragFrom_ = pt;
    RECT rc{};
    GetWindowRect(hwnd_, &rc);
    winFrom_ = POINT{rc.left, rc.top};
    SetCapture(hwnd_);
}

void StatusBar::OnDragMove() {
    if (!dragging_) return;
    POINT pt{};
    GetCursorPos(&pt);
    const int dx = pt.x - dragFrom_.x;
    const int dy = pt.y - dragFrom_.y;
    if (abs(dx) > 3 || abs(dy) > 3) moved_ = true;
    if (!moved_) return;

    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi);
    int nx = winFrom_.x + dx;
    int ny = winFrom_.y + dy;
    nx = (std::max)((int)mi.rcWork.left, (std::min)(nx, (int)mi.rcWork.right - width_));
    ny = (std::max)((int)mi.rcWork.top, (std::min)(ny, (int)mi.rcWork.bottom - height_));
    SetWindowPos(hwnd_, HWND_TOPMOST, nx, ny, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
}

void StatusBar::OnDragEnd() {
    if (!dragging_) return;
    dragging_ = false;
    ReleaseCapture();
    if (moved_) {
        RECT rc{};
        GetWindowRect(hwnd_, &rc);
        x_ = rc.left;
        y_ = rc.top;
        SaveConfig();
    }
}

void StatusBar::UpdateTray(bool add) {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = 1;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_TRAY;
    nid.hIcon = icon_;
    wcscpy_s(nid.szTip, L"雪翼五笔状态栏");
    if (add) {
        if (Shell_NotifyIconW(NIM_ADD, &nid)) iconAdded_ = true;
    } else {
        Shell_NotifyIconW(NIM_DELETE, &nid);
        iconAdded_ = false;
    }
}

static void AddChecked(HMENU m, int id, const wchar_t* text, bool on) {
    AppendMenuW(m, MF_STRING | (on ? MF_CHECKED : 0), id, text);
}

void StatusBar::ShowTrayMenu() {
    const snow::Config& c = cfg_.Get();
    HMENU hm = CreatePopupMenu();

    // 输入模式
    HMENU mode = CreatePopupMenu();
    AddChecked(mode, kMenuModeBase + 0, L"五笔 86", c.mode == snow::kModeWubi);
    AddChecked(mode, kMenuModeBase + 1, L"ABC 拼音（全拼 / 简拼）", c.mode == snow::kModePinyin);
    AddChecked(mode, kMenuModeBase + 2, L"五笔 + 拼音 混输", c.mode == snow::kModeMix);
    AppendMenuW(hm, MF_POPUP, (UINT_PTR)mode, L"输入模式");

    // 全角 / 半角
    HMENU punct = CreatePopupMenu();
    AddChecked(punct, kMenuPunctFull, L"全角标点（，。！）", c.fullpunct);
    AddChecked(punct, kMenuPunctHalf, L"半角标点（,.!）", !c.fullpunct);
    AppendMenuW(punct, MF_SEPARATOR, 0, nullptr);
    AddChecked(punct, kMenuFullShape, L"英文模式字母数字也用全角", c.fullshape);
    AppendMenuW(hm, MF_POPUP, (UINT_PTR)punct, L"全角 / 半角");

    // 中英切换键
    HMENU shift = CreatePopupMenu();
    for (int i = 0; i < 4; ++i) {
        const std::wstring label = std::wstring(snow::ShiftModeName(i)) + L"（切换输入模式）";
        AddChecked(shift, kMenuShiftBase + i, label.c_str(), c.shiftMode == i);
    }
    AppendMenuW(hm, MF_POPUP, (UINT_PTR)shift, L"输入模式切换键（Shift）");

    AppendMenuW(hm, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hm, MF_STRING, kMenuNewWord, L"新词管理…");
    AppendMenuW(hm, MF_STRING, kMenuDict, L"词库管理…");
    AppendMenuW(hm, MF_STRING, kMenuHotkeys, L"快捷键设置…");

    // 高级：自动转拼音 / 高频词升格 / 四码选单 / 候选数
    HMENU adv = CreatePopupMenu();
    AddChecked(adv, kMenuAdvAutoPy, L"五笔打不出自动转拼音", c.autoPinyin);
    AddChecked(adv, kMenuAdvFreq, L"高频词自动前移升格", c.freqAdjust);
    AddChecked(adv, kMenuAdvFour, L"四码弹出选单（可管理词条）", c.fourCodeMenu);
    AppendMenuW(adv, MF_SEPARATOR, 0, nullptr);
    HMENU page = CreatePopupMenu();
    wchar_t pn[32];
    for (int n = 1; n <= 9; ++n) {
        wsprintfW(pn, L"每页 %d 个", n);
        AddChecked(page, kMenuPageBase + n, pn, c.pageSize == n);
    }
    AppendMenuW(adv, MF_POPUP, (UINT_PTR)page, L"每页候选数");
    AppendMenuW(adv, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(adv, MF_STRING, kMenuClearFreq, L"清空自动调频记录…");
    AppendMenuW(hm, MF_POPUP, (UINT_PTR)adv, L"高级选项");

    AppendMenuW(hm, MF_SEPARATOR, 0, nullptr);
    HMENU skin = CreatePopupMenu();
    for (int i = 0; i < kSkinCount; ++i)
        AddChecked(skin, kMenuSkinBase + i, kSkins[i].name, i == skin_);
    AppendMenuW(hm, MF_POPUP, (UINT_PTR)skin, L"更换皮肤");

    AppendMenuW(hm, MF_SEPARATOR, 0, nullptr);
    AddChecked(hm, kMenuCompact, L"精简面板（少显示内容）", compact_);
    AppendMenuW(hm, MF_STRING, kMenuHide, visible_ ? L"隐藏状态栏" : L"显示状态栏");
    AppendMenuW(hm, MF_STRING, kMenuCheckUpdate, L"检查更新…");
    AppendMenuW(hm, MF_STRING, kMenuFeedback, L"反馈与建议…");
    AppendMenuW(hm, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hm, MF_STRING, kMenuExit, L"退出状态栏");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    const int cmd = TrackPopupMenu(hm, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                   pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(hm);
    if (cmd) OnMenu(cmd);
}

void StatusBar::OnMenu(int cmd) {
    auto modify = [&](std::function<void(snow::Config&)> fn) {
        cfg_.Modify(fn);
        last_ = cfg_.Get();
        Repaint();
    };

    if (cmd >= kMenuSkinBase && cmd < kMenuSkinBase + kSkinCount) {
        skin_ = cmd - kMenuSkinBase;
        SaveConfig();
        Repaint();
    } else if (cmd >= kMenuModeBase && cmd < kMenuModeBase + 3) {
        modify([&](snow::Config& c) { c.mode = cmd - kMenuModeBase; });
    } else if (cmd == kMenuPunctFull) {
        modify([](snow::Config& c) { c.fullpunct = true; });
    } else if (cmd == kMenuPunctHalf) {
        modify([](snow::Config& c) { c.fullpunct = false; });
    } else if (cmd == kMenuFullShape) {
        modify([](snow::Config& c) { c.fullshape = !c.fullshape; });
    } else if (cmd >= kMenuShiftBase && cmd < kMenuShiftBase + 4) {
        modify([&](snow::Config& c) { c.shiftMode = cmd - kMenuShiftBase; });
    } else if (cmd == kMenuNewWord) {
        ShowDict(true);
    } else if (cmd == kMenuDict) {
        ShowDict(false);
    } else if (cmd == kMenuHotkeys) {
        ShowHotkeys();
    } else if (cmd == kMenuAdvAutoPy) {
        modify([](snow::Config& c) { c.autoPinyin = !c.autoPinyin; });
    } else if (cmd == kMenuAdvFreq) {
        modify([](snow::Config& c) { c.freqAdjust = !c.freqAdjust; });
    } else if (cmd == kMenuAdvFour) {
        modify([](snow::Config& c) { c.fourCodeMenu = !c.fourCodeMenu; });
    } else if (cmd > kMenuPageBase && cmd <= kMenuPageBase + 9) {
        modify([&](snow::Config& c) { c.pageSize = cmd - kMenuPageBase; });
    } else if (cmd == kMenuClearFreq) {
        snow::UserDict d;
        d.Load(AppDataDir() + L"\\user.dict.tsv");
        d.ClearFreq();
        MessageBoxW(nullptr, L"已清空自动调频记录，候选顺序回到词库默认权重。",
                    L"雪翼五笔 · 高频词升格", MB_OK | MB_ICONINFORMATION);
    } else if (cmd == kMenuCompact) {
        compact_ = !compact_;
        SaveConfig();
        Layout();
        Repaint();
    } else if (cmd == kMenuHide) {
        ToggleVisible(!visible_);
    } else if (cmd == kMenuFeedback) {
        OpenFeedback();
    } else if (cmd == kMenuCheckUpdate) {
        CheckUpdate();
    } else if (cmd == kMenuExit) {
        PostMessageW(hwnd_, WM_CLOSE, 0, 0);
    }
}

void StatusBar::ToggleVisible(bool show) {
    visible_ = show;
    SaveConfig();
    ShowWindow(hwnd_, show ? SW_SHOWNOACTIVATE : SW_HIDE);
    if (show) Repaint();
}

void StatusBar::OpenFeedback() {
    const snow::Config& c = cfg_.Get();
    std::wstring body = L"雪翼五笔 " + std::wstring(kVersion) + L" 问题反馈\r\n";
    body += L"--------------------------------\r\n";
    body += L"模式: "; body += snow::ModeName(c.mode);
    body += L"\r\n中英: "; body += c.chinese ? L"中文" : L"英文";
    body += L"\r\n标点: "; body += c.fullpunct ? L"全角" : L"半角";
    body += L"\r\n皮肤: "; body += kSkins[skin_].name;
    body += L"\r\n--------------------------------\r\n";
    body += L"请在这里描述问题（哪个软件、什么操作、期望结果）：\r\n\r\n";

    int n = WideCharToMultiByte(CP_UTF8, 0, body.c_str(), (int)body.size(), nullptr, 0, nullptr, nullptr);
    std::string u(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, body.c_str(), (int)body.size(), u.data(), n, nullptr, nullptr);
    static const char* hex = "0123456789ABCDEF";
    std::string enc;
    for (unsigned char ch : u) {
        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
            (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.' || ch == '~') {
            enc.push_back((char)ch);
        } else {
            enc.push_back('%');
            enc.push_back(hex[ch >> 4]);
            enc.push_back(hex[ch & 0xF]);
        }
    }
    std::string url = "mailto:sinopartsghana@gmail.com?subject=";
    url += "SnowWubi%20v1.2.0%20feedback&body=" + enc;
    std::wstring wurl(url.begin(), url.end());
    ShellExecuteW(nullptr, L"open", wurl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void StatusBar::CheckUpdate() {
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(hinst_, exe, MAX_PATH);
    std::wstring dir(exe);
    dir = dir.substr(0, dir.find_last_of(L'\\'));
    const std::wstring json = ReadFileUtf8(dir + L"\\update.json");
    const std::wstring latest = JsonStr(json, L"version");
    const std::wstring url = JsonStr(json, L"url");
    const std::wstring ver = kVersion;

    std::wstring msg;
    if (latest.empty()) {
        msg = L"当前版本：" + ver +
              L"\n\n未找到更新源 update.json。\n如需检查更新，请把 update.json 放到安装目录。";
        MessageBoxW(nullptr, msg.c_str(), L"雪翼五笔 · 检查更新", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (latest == ver) {
        msg = L"当前版本：" + ver + L"\n已是最新版本。";
        MessageBoxW(nullptr, msg.c_str(), L"雪翼五笔 · 检查更新", MB_OK | MB_ICONINFORMATION);
        return;
    }
    msg = L"发现新版本：" + latest + L"\n当前版本：" + ver + L"\n\n是否现在打开下载页面？";
    if (MessageBoxW(nullptr, msg.c_str(), L"雪翼五笔 · 检查更新",
                    MB_YESNO | MB_ICONQUESTION) == IDYES && !url.empty()) {
        ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

LRESULT CALLBACK StatusBar::WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    StatusBar* self = reinterpret_cast<StatusBar*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<StatusBar*>(cs->lpCreateParams);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        // 此刻 CreateWindowEx 还没返回，hwnd_ 仍为空，必须直接用 h 走默认处理
        return DefWindowProcW(h, msg, wp, lp);
    }
    if (!self) return DefWindowProcW(h, msg, wp, lp);
    return self->Handle(msg, wp, lp);
}

LRESULT StatusBar::Handle(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd_, &ps);
            RECT rc{};
            GetClientRect(hwnd_, &rc);
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
            HGDIOBJ ob = SelectObject(mem, bmp);
            Paint(mem, rc);
            BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
            SelectObject(mem, ob);
            DeleteObject(bmp);
            DeleteDC(mem);
            EndPaint(hwnd_, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_TIMER:
            if (wp == kTimerWatch) Watch();
            return 0;
        case WM_HOTKEY:
            if (wp == kHotkeyIdChinese) {
                cfg_.Modify([](snow::Config& c) { c.chinese = !c.chinese; });
                last_ = cfg_.Get();
                Repaint();
            } else {
                OnHotkey((int)wp - kHotkeyIdBase);
            }
            return 0;
        case WM_SHOW_DICT:
            ShowDict(wp != 0);
            return 0;
        case WM_SHOW_HOTKEYS:
            ShowHotkeys();
            return 0;
        case WM_LBUTTONDOWN:
            OnDragStart();
            return 0;
        case WM_MOUSEMOVE:
            if (dragging_ && (wp & MK_LBUTTON)) OnDragMove();
            return 0;
        case WM_LBUTTONUP: {
            const bool wasDragging = dragging_;
            const bool moved = moved_;
            OnDragEnd();
            if (wasDragging && !moved) OnClick(GET_X_LPARAM(lp));
            return 0;
        }
        case WM_RBUTTONUP:
            ShowTrayMenu();
            return 0;
        case WM_TRAY:
            if (LOWORD(lp) == WM_LBUTTONUP) ToggleVisible(!visible_);
            else if (LOWORD(lp) == WM_RBUTTONUP) ShowTrayMenu();
            return 0;
        case WM_CLOSE:
            for (int i = 0; i < snow::kHkCount; ++i)
                UnregisterHotKey(hwnd_, kHotkeyIdBase + i);
            UpdateTray(false);
            DestroyWindow(hwnd_);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd_, kTimerWatch);
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

int StatusBar::Run() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

static void EnableDpiAwareness() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        using SetCtxFn = BOOL(WINAPI*)(void*);
        auto setCtx = reinterpret_cast<SetCtxFn>(
            GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (setCtx && setCtx((void*)-4)) return;
    }
    HMODULE shcore = LoadLibraryW(L"shcore.dll");
    if (shcore) {
        using SetAwFn = HRESULT(WINAPI*)(int);
        auto setAw = reinterpret_cast<SetAwFn>(GetProcAddress(shcore, "SetProcessDpiAwareness"));
        if (setAw) setAw(2);
    }
}

static void CheckUpgradeNotice() {
    wchar_t buf[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, buf))) return;
    const std::wstring path = std::wstring(buf) + L"\\SnowWubi\\upgrade_pending.flag";
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    CloseHandle(f);
    DeleteFileW(path.c_str());
    MessageBoxW(nullptr,
        L"雪翼五笔组件已更新。\n\n"
        L"部分已打开的程序仍在运行旧版输入法组件，v1.3 新功能"
        L"（左 Shift 切模式、Ctrl+空格切中英、反向编码标注、精简面板等）"
        L"需要关闭重开这些程序，或重启电脑后才会生效。\n\n"
        L"临时办法：用 Ctrl+空格切到英文模式，再复制粘贴。",
        L"雪翼五笔 · 更新提示",
        MB_OK | MB_ICONINFORMATION | MB_TOPMOST | MB_SETFOREGROUND);
}

int WINAPI wWinMain(HINSTANCE hinst, HINSTANCE, PWSTR cmdline, int) {
    EnableDpiAwareness();
    CheckUpgradeNotice();
    const bool wantDict = cmdline && wcsstr(cmdline, L"/dict") != nullptr;
    const bool wantHotkeys = cmdline && wcsstr(cmdline, L"/hotkeys") != nullptr;
    // 验收探针用独立互斥体，避免机器上残留的旧/提权状态栏实例吞掉窗口
    const bool probeInstance = cmdline && wcsstr(cmdline, L"/probe") != nullptr;

    HANDLE once = CreateMutexW(nullptr, TRUE,
                               probeInstance ? L"SnowWubiStatusBarProbe" : kMutex);
    if (once && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND exist = FindWindowW(kClass, nullptr);
        if (exist) {
            if (wantDict) PostMessageW(exist, WM_SHOW_DICT, 0, 0);
            else if (wantHotkeys) PostMessageW(exist, WM_SHOW_HOTKEYS, 0, 0);
            else {
                ShowWindow(exist, SW_SHOWNOACTIVATE);
                SetWindowPos(exist, HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            }
        }
        return 0;
    }

    StatusBar bar;
    const int rc = bar.Init(hinst);
    if (rc == 0) return 2;
    if (rc < 0) return 3;
    if (wantDict) PostMessageW(bar.hwnd(), WM_SHOW_DICT, 1, 0);
    if (wantHotkeys) PostMessageW(bar.hwnd(), WM_SHOW_HOTKEYS, 0, 0);
    return bar.Run();
}
