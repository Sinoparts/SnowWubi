// 雪翼五笔 · 拼音词库（SWP1）
//
// 与五笔 .lex 分开：拼音编码是变长 a-z 串，压不进 CodeKey 的 32 位键。
// 这里采用「按 code 字节串排序 + 二分定位 + 前缀范围扫描」，支持全拼与简拼。
// 文件一次性读入内存后即关闭句柄，升级时可直接覆盖。
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "snow_types.h"

namespace snow {

#pragma pack(push, 1)
struct PyHeader {
    char     magic[4];      // "SWP1"
    uint32_t version;       // 1
    uint32_t entryCount;
    uint32_t candCount;
    uint32_t poolSize;      // TextPool 字节
    uint32_t indexOff;
    uint32_t candOff;
    uint32_t poolOff;
    uint32_t codeSize;      // CodePool 字节
    uint32_t codeOff;
};
struct PyEntry {
    uint32_t codeOff;
    uint16_t codeLen;
    uint16_t flags;         // 保留
    uint32_t first;
    uint32_t count;
};
struct PyCand {
    uint32_t textOff;
    uint16_t textLen;
    uint16_t flags;
    uint32_t weight;
};
#pragma pack(pop)

static_assert(sizeof(PyHeader) == 40, "PyHeader 必须是 40 字节");
static_assert(sizeof(PyEntry) == 16, "PyEntry 必须是 16 字节");
static_assert(sizeof(PyCand) == 12, "PyCand 必须是 12 字节");

class PinyinLex {
public:
    bool Load(const std::wstring& path, std::wstring* err);
    bool loaded() const { return base_ != nullptr; }
    size_t entry_count() const { return hdr_ ? hdr_->entryCount : 0; }
    size_t cand_count() const { return hdr_ ? hdr_->candCount : 0; }

    // 精确 + 前缀查询：prefix 为用户已输入的连续小写字母。
    // 结果按 (权重降序, 文本升序) 排好，最多 limit 条。
    void Query(const std::wstring& prefix, std::vector<Candidate>* out,
               size_t limit = 60) const;

    // v1.3：拼音候选即时反查拼音（取最长码，通常是全拼），用于展示
    bool PinyinForText(const std::wstring& text, std::wstring* code) const;

private:
    void BuildReverse();
    // 返回第 i 个 code 的指针与长度（指向 CodePool，非 NUL 结尾）
    const char* CodeAt(size_t i, size_t* len) const;
    int  CmpCode(size_t i, const std::string& key) const;
    bool StartsWith(size_t i, const std::string& key) const;

    std::unordered_map<std::wstring, std::wstring> textToCode_;

    std::vector<uint8_t> data_;
    const uint8_t* base_ = nullptr;
    const PyHeader* hdr_ = nullptr;
    size_t size_ = 0;
};

}  // namespace snow
