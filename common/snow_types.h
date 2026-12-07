// 雪翼五笔 · 自研引擎 — 公共类型
// 目标：零第三方依赖，只用 C++17 标准库 + Win32。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace snow {

// 候选来源：v1.3 用它在混输里保证「用户新词 > 五笔 > 拼音」的硬优先级
enum CandidateSource : int {
    kSrcWubi   = 0,
    kSrcPinyin = 1,
    kSrcUser   = 2,
};

// 候选词
struct Candidate {
    std::wstring text;
    int32_t weight = 0;      // 越大越靠前
    int32_t fixedRank = -1;  // >=0 表示用户锁定，按此序优先
    bool user = false;       // 是否来自用户词库
    int  source = kSrcWubi;  // 来源，决定反向标注显示五笔码还是拼音
};

// 词库头，与 tools/build_engine_table.py 写出的格式严格一致
#pragma pack(push, 1)
struct LexHeader {
    char     magic[4];   // "SWX1"
    uint32_t version;
    uint32_t entryCount;
    uint32_t candCount;
    uint32_t poolSize;
    uint32_t indexOff;
    uint32_t candOff;
    uint32_t poolOff;
};
struct LexEntry {
    uint32_t key;
    uint32_t first;
    uint32_t count;
};
struct LexCand {
    uint32_t textOff;
    uint16_t textLen;
    uint16_t flags;
    uint32_t weight;
};
#pragma pack(pop)

static_assert(sizeof(LexHeader) == 32, "LexHeader 必须是 32 字节");
static_assert(sizeof(LexEntry) == 12, "LexEntry 必须是 12 字节");
static_assert(sizeof(LexCand) == 12, "LexCand 必须是 12 字节");

// 五笔编码 -> 32 位键；与 Python 侧 code_key() 完全一致
inline uint32_t CodeKey(const std::wstring& code) {
    uint32_t v = 0;
    for (wchar_t ch : code) {
        v = (v << 5) | static_cast<uint32_t>(ch - L'a');
    }
    const size_t n = code.size();
    if (n >= 4) return (4u << 20) | v;
    return (static_cast<uint32_t>(n) << 20) | (v << (5 * (4 - n)));
}

inline bool IsCodeChar(wchar_t ch) { return ch >= L'a' && ch <= L'y'; }

}  // namespace snow
