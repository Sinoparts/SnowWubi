// 雪翼五笔 · 统一配置层（跨进程共享的唯一真相）
//
// 三个进程读同一份文件：TSF 输入法 DLL、桌面状态栏、引擎测试台。
// 文件：%APPDATA%\SnowWubi\engine_state.json
//
// v1.2 之前只有 chinese / fullpunct 两个字段。这里沿用同一个文件而不是另起
// 炉灶，是为了让升级过程中旧版 DLL 仍能读到它认识的两个字段；所有新字段
// 在缺失时一律取默认值，读写都走极简 JSON（不引第三方库）。
//
// 写入一律「先按 mtime 刷新到最新 → 只改目标字段 → 全量原子替换」，
// 避免状态栏改模式时把输入法刚写的中英态冲掉，反之亦然。
#pragma once

#include <functional>
#include <string>

namespace snow {

enum InputMode : int {
    kModeWubi   = 0,   // 五笔 86
    kModePinyin = 1,   // ABC 拼音（全拼 + 简拼）
    kModeMix    = 2,   // 五笔 + 拼音混输
};

enum ShiftMode : int {
    kShiftLeft   = 0,  // 仅左 Shift 循环切换输入模式（默认，用户明确要求）
    kShiftRight  = 1,  // 仅右 Shift
    kShiftEither = 2,  // 左右均可
    kShiftOff    = 3,  // 关闭 Shift 切换
};

enum HotkeyAction : int {
    kHkMode    = 0,   // 循环切换输入模式
    kHkDict    = 1,   // 打开词库 / 新词管理
    kHkPunct   = 2,   // 切换全角 / 半角
    kHkChinese = 3,   // 切换中英
    kHkCount   = 4,
};

struct HotkeyPreset {
    const wchar_t* name;   // 菜单里显示的名字
    unsigned mods;         // MOD_CONTROL / MOD_SHIFT / MOD_ALT 组合，0=关闭
    unsigned vk;
};

extern const HotkeyPreset kHotkeyPresets[];
extern const int kHotkeyPresetCount;

struct Config {
    bool chinese    = true;        // 中文 / 英文（英文整键直通）
    bool fullpunct  = true;        // 全角标点 / 半角标点
    bool fullshape  = false;       // 英文模式下字母数字也输出全角
    int  mode       = kModeMix;    // v1.3：默认五笔 + 拼音混输（用户明确要求）
    bool autoPinyin = true;        // 五笔打不出时自动转拼音
    bool freqAdjust = true;        // 高频词自动前移升格
    bool fourCodeMenu = true;      // 四码弹出选单（关闭则四码唯一自动上屏）
    int  pageSize   = 5;           // 每页候选数
    int  shiftMode  = kShiftLeft;  // 中英切换用哪个 Shift
    int  hotkeys[kHkCount] = {0, 0, 0, 0};   // 热键预设索引，0=关闭

    int  maxCodeLen() const;       // 五笔 4 / 拼音 16 / 混输 16
    bool codeChar(wchar_t ch) const;  // 五笔 a-y / 拼音 a-z
};

const wchar_t* ModeName(int mode);
const wchar_t* ShortModeName(int mode);   // 状态栏精简面板用：五笔 / 拼音 / 五+拼
const wchar_t* ShiftModeName(int sm);
int NextMode(int mode);   // 左 Shift 循环：五笔+拼音 → 拼音 → 五笔 → 五笔+拼音

class ConfigFile {
public:
    // dir 为 %APPDATA%\SnowWubi；文件不存在时不创建，等第一次 Set 再写
    void Init(const std::wstring& dir,
              const std::wstring& filename = std::wstring(L"engine_state.json"));

    // 每次调用都按文件时间戳判断是否重载，外部改配置后下一次按键即生效
    const Config& Get();

    void Set(const Config& c);
    void Modify(const std::function<void(Config&)>& fn);

    const std::wstring& path() const { return path_; }

private:
    bool LoadInternal(const char* json);
    void SaveInternal();
    bool Refresh(bool force);
    static int FindInt(const char* json, const char* key, int fallback);
    static std::string FindStr(const char* json, const char* key);

    std::wstring path_;
    Config cfg_;
    unsigned long long stamp_ = 0;   // FILETIME 拼成的 64 位
    bool inited_ = false;
};

}  // namespace snow
