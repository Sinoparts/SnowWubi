// 雪翼五笔 · 词库读取（只读文件映射 + 二分查找）
#pragma once

#include <windows.h>

#include <string>
#include <unordered_map>
#include <vector>

#include "snow_types.h"

namespace snow {

class Lexicon {
public:
    Lexicon() = default;
    ~Lexicon();
    Lexicon(const Lexicon&) = delete;
    Lexicon& operator=(const Lexicon&) = delete;

    // 加载 .lex，失败返回 false 并填 err
    bool Load(const std::wstring& path, std::wstring* err);

    // 精确编码查询，结果已按 (weight 降序, 文本升序) 排好
    void Query(const std::wstring& code, std::vector<Candidate>* out) const;

    // v1.3 反向索引：拼音候选要即时显示五笔码，新词编入时要自动生成编码。
    bool CodeForText(const std::wstring& text, std::wstring* code) const;
    bool CodeForChar(wchar_t ch, std::wstring* code) const;
    // 按五笔词组规则为任意文本生成 1–4 码；生不出时返回空串
    std::wstring EncodeWord(const std::wstring& text) const;

    bool loaded() const { return base_ != nullptr; }
    size_t entry_count() const { return hdr_ ? hdr_->entryCount : 0; }
    size_t cand_count() const { return hdr_ ? hdr_->candCount : 0; }

private:
    // 整个词库一次性读进内存：2MB 级别，代价可忽略，
    // 好处是加载完就不再占用文件，升级时可以直接覆盖 .lex。
    std::vector<uint8_t> data_;
    const uint8_t* base_ = nullptr;
    size_t size_ = 0;
    const LexHeader* hdr_ = nullptr;

    const LexEntry* entries() const;
    const LexCand* cands() const;
    const wchar_t* pool() const;
    const LexEntry* Find(uint32_t key) const;
    void BuildReverse();

    std::unordered_map<std::wstring, std::wstring> textToCode_;
    std::unordered_map<wchar_t, std::wstring> charToCode_;
};

}  // namespace snow
