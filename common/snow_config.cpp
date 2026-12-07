// 雪翼五笔 · 统一配置层实现
#include "snow_config.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace snow {

const HotkeyPreset kHotkeyPresets[] = {
    {L"关闭（不占用任何组合键）",        0,             0},
    // v1.3：全部改为「两键组合」，参考极点 / 极品风格，且只用标点键。
    // 刻意不提供任何 Ctrl+字母：Ctrl+C / Ctrl+V / Ctrl+A / Ctrl+S / Ctrl+Z
    // 属于系统与应用常用快捷键，绝不能被输入法注册为全局热键。
    {L"Ctrl+;",                          MOD_CONTROL,   VK_OEM_1},
    {L"Ctrl+/",                          MOD_CONTROL,   VK_OEM_2},
    {L"Ctrl+'",                          MOD_CONTROL,   VK_OEM_7},
    {L"Ctrl+`",                          MOD_CONTROL,   VK_OEM_3},
    {L"Alt+;",                           MOD_ALT,       VK_OEM_1},
    {L"Alt+/",                           MOD_ALT,       VK_OEM_2},
    {L"Alt+'",                           MOD_ALT,       VK_OEM_7},
};
const int kHotkeyPresetCount = (int)(sizeof(kHotkeyPresets) / sizeof(kHotkeyPresets[0]));

const wchar_t* ModeName(int mode) {
    switch (mode) {
        case kModePinyin: return L"ABC拼音";
        case kModeMix:    return L"五笔+拼音";
        default:          return L"五笔86";
    }
}

const wchar_t* ShortModeName(int mode) {
    switch (mode) {
        case kModePinyin: return L"拼音";
        case kModeMix:    return L"五+拼";
        default:          return L"五笔";
    }
}

int NextMode(int mode) {
    // 用户指定的循环顺序：五笔+拼音 → 拼音 → 五笔 → 五笔+拼音
    switch (mode) {
        case kModeMix:    return kModePinyin;
        case kModePinyin: return kModeWubi;
        default:          return kModeMix;
    }
}

const wchar_t* ShiftModeName(int sm) {
    switch (sm) {
        case kShiftRight:  return L"右 Shift";
        case kShiftEither: return L"左右 Shift";
        case kShiftOff:    return L"关闭";
        default:           return L"左 Shift";
    }
}

int Config::maxCodeLen() const {
    return mode == kModeWubi ? 4 : 16;
}

bool Config::codeChar(wchar_t ch) const {
    if (ch >= L'a' && ch <= L'y') return true;
    // 拼音用得到 z（za / zuo / zhong …），五笔编码不含 z
    return mode != kModeWubi && ch == L'z';
}

int ConfigFile::FindInt(const char* json, const char* key, int fallback) {
    if (!json) return fallback;
    std::string pat = std::string("\"") + key + "\"";
    const char* p = strstr(json, pat.c_str());
    if (!p) return fallback;
    p += pat.size();
    p = strchr(p, ':');
    if (!p) return fallback;
    ++p;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    bool neg = false;
    if (*p == '-') { neg = true; ++p; }
    if (*p < '0' || *p > '9') return fallback;
    long v = 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10 + (*p - '0');
        if (v > 1000000) return fallback;
        ++p;
    }
    return neg ? -(int)v : (int)v;
}

static unsigned long long StampOf(const FILETIME& ft) {
    return ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

static int ClampInt(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

std::string ConfigFile::FindStr(const char* json, const char* key) {
    if (!json) return "";
    std::string pat = std::string("\"") + key + "\"";
    const char* p = strstr(json, pat.c_str());
    if (!p) return "";
    p = strchr(p + pat.size(), ':');
    if (!p) return "";
    ++p;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    if (*p != '"') return "";
    ++p;
    const char* e = strchr(p, '"');
    if (!e) return "";
    return std::string(p, e);
}

bool ConfigFile::LoadInternal(const char* json) {
    Config c;
    c.chinese      = FindInt(json, "chinese",      1) != 0;
    c.fullpunct    = FindInt(json, "fullpunct",    1) != 0;
    c.fullshape    = FindInt(json, "fullshape",    0) != 0;
    c.mode         = ClampInt(FindInt(json, "mode",        kModeMix), 0, 2);
    // 一次性默认迁移：旧版本（1.2.x）配置文件里写死的 mode=0 不应把
    // v1.3 的新默认「五笔+拼音」覆盖掉；只迁移旧版本，用户之后的选择照常保留。
    if (FindStr(json, "version") != "1.3.0") c.mode = kModeMix;
    c.autoPinyin   = FindInt(json, "auto_pinyin",  1) != 0;
    c.freqAdjust   = FindInt(json, "freq_adjust",  1) != 0;
    c.fourCodeMenu = FindInt(json, "four_code_menu", 1) != 0;
    c.pageSize     = ClampInt(FindInt(json, "page_size",  5), 1, 9);
    c.shiftMode    = ClampInt(FindInt(json, "shift_mode", kShiftLeft), 0, 3);
    for (int i = 0; i < kHkCount; ++i) {
        std::string k = "hk" + std::to_string(i);
        c.hotkeys[i] = ClampInt(FindInt(json, k.c_str(), 0), 0, kHotkeyPresetCount - 1);
    }
    cfg_ = c;
    return true;
}

bool ConfigFile::Refresh(bool force) {
    if (path_.empty()) return false;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path_.c_str(), GetFileExInfoStandard, &fad)) return false;
    const unsigned long long stamp = StampOf(fad.ftLastWriteTime);
    if (!force && inited_ && stamp == stamp_) return false;

    stamp_ = stamp;
    inited_ = true;
    HANDLE f = CreateFileW(path_.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char buf[8192]{};
    DWORD read = 0;
    ReadFile(f, buf, sizeof(buf) - 1, &read, nullptr);
    CloseHandle(f);
    buf[read] = 0;
    return LoadInternal(buf);
}

void ConfigFile::Init(const std::wstring& dir, const std::wstring& filename) {
    path_ = dir + L"\\" + filename;
    Refresh(true);
}

const Config& ConfigFile::Get() {
    Refresh(false);
    return cfg_;
}

void ConfigFile::SaveInternal() {
    if (path_.empty()) return;
    char num[64];
    std::string j = "{\n";
    auto kv = [&](const char* k, int v) {
        j += "  \""; j += k; j += "\": ";
        std::snprintf(num, sizeof num, "%d", v);
        j += num; j += ",\n";
    };
    kv("chinese",       cfg_.chinese ? 1 : 0);
    kv("fullpunct",     cfg_.fullpunct ? 1 : 0);
    kv("fullshape",     cfg_.fullshape ? 1 : 0);
    kv("mode",          cfg_.mode);
    kv("auto_pinyin",   cfg_.autoPinyin ? 1 : 0);
    kv("freq_adjust",   cfg_.freqAdjust ? 1 : 0);
    kv("four_code_menu",cfg_.fourCodeMenu ? 1 : 0);
    kv("page_size",     cfg_.pageSize);
    kv("shift_mode",    cfg_.shiftMode);
    for (int i = 0; i < kHkCount; ++i) {
        std::string k = "hk" + std::to_string(i);
        kv(k.c_str(), cfg_.hotkeys[i]);
    }
    j += "  \"version\": \"1.3.0\"\n}\n";

    const std::wstring tmp = path_ + L".tmp";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    const BOOL ok = WriteFile(f, j.data(), (DWORD)j.size(), &written, nullptr);
    FlushFileBuffers(f);
    CloseHandle(f);
    if (!ok || written != j.size()) { DeleteFileW(tmp.c_str()); return; }
    if (!MoveFileExW(tmp.c_str(), path_.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
        return;
    }
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(path_.c_str(), GetFileExInfoStandard, &fad)) {
        stamp_ = StampOf(fad.ftLastWriteTime);
        inited_ = true;
    }
}

void ConfigFile::Set(const Config& c) {
    cfg_ = c;
    SaveInternal();
}

void ConfigFile::Modify(const std::function<void(Config&)>& fn) {
    Refresh(false);          // 先追上别的进程刚写的改动
    fn(cfg_);
    SaveInternal();
}

}  // namespace snow
