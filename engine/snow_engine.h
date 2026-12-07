// 雪翼五笔 · 输入状态机（不依赖 Rime / Weasel / 任何输入法框架）
#pragma once

#include <string>
#include <vector>

#include "snow_config.h"
#include "snow_lex.h"
#include "snow_pinyin.h"
#include "snow_types.h"
#include "snow_user.h"

namespace snow {

class Engine {
public:
    // v1.2：多了一个拼音词库路径。拼音词库缺失时降级为「拼音模式不可用」，
    // 五笔仍正常工作，不会让整个输入法起不来。
    bool Init(const std::wstring& lexPath, const std::wstring& pyPath,
              const std::wstring& userPath, std::wstring* err);
    // 兼容旧调用（无拼音词库）
    bool Init(const std::wstring& lexPath, const std::wstring& userPath,
              std::wstring* err);

    // 每次按键前由 TSF 灌入最新配置；配置变化立刻影响后续输入
    void SetConfig(const Config& c);
    const Config& config() const { return cfg_; }

    // 处理一个字符。返回 true 表示引擎消费了它。
    // 若触发四码唯一自动上屏，*commit 会被填上要上屏的文本。
    // allowAutoCommit=false 时不做自动上屏（造词过程中需要用户显式确认）。
    bool HandleChar(wchar_t ch, std::wstring* commit, bool allowAutoCommit = true);

    bool Backspace();
    void Reset();

    // 选第 idx 个候选（0 起，指当前页内的序号）。成功则填 *commit 并重置。
    // 选中即累计词频（高频词自动前移升格），写回用户词库，跨进程持久。
    bool Select(size_t idx, std::wstring* commit);

    // 当前编码与候选（候选为全部结果，不只是当前页）
    const std::wstring& code() const { return code_; }
    const std::vector<Candidate>& candidates() const { return cands_; }

    // ---- 分页 ----
    size_t page() const { return page_; }
    size_t pageSize() const { return pageSize_; }
    void setPageSize(size_t n) { pageSize_ = n < 1 ? 1 : n; }
    size_t pageCount() const;
    size_t pageBegin() const;
    size_t pageLen() const;
    bool TurnPage(int delta);
    bool GotoPage(size_t p);

    // ---- 造词 ----
    bool AddPhraseSegment(size_t idx);
    bool FinishPhrase(std::wstring* text, std::wstring* code, bool* saved);
    void CancelPhrase();
    bool phraseActive() const { return !phrase_.empty(); }
    const std::wstring& phraseText() const { return phrase_; }
    const std::wstring& phraseCode() const { return phraseCode_; }

    // ---- 词库操作 ----
    bool AddUserWord(const std::wstring& text, const std::wstring& code);
    bool RemoveCandidate(const Candidate& cand);
    bool FixCandidate(const std::wstring& text, const std::wstring& code);
    bool ClearFix(const std::wstring& text, const std::wstring& code);
    bool MoveCandidate(const std::wstring& text, const std::wstring& code, int delta);
    UserDict& user() { return user_; }
    Lexicon& lex() { return lex_; }
    PinyinLex& pinyin() { return pinyin_; }

    // v1.3 反向标注：五笔出来的字给拼音，拼音出来的字/词给五笔编码
    std::wstring WubiFor(const std::wstring& text) const;
    std::wstring PinyinFor(const std::wstring& text) const;

    // ---- 状态提示（给候选窗 hint） ----
    bool autoPinyinActive() const { return autoPinyin_; }   // 五笔无候选，已转拼音
    bool fourCodeMenuActive() const;                        // 满四码，弹出选单等待选择
    bool pinyinAvailable() const { return pinyinLoaded_; }

    size_t maxCodeLen = 4;   // 随模式变化：五笔 4 / 拼音 16 / 混输 16

private:
    void Refresh();
    void Merge(std::vector<Candidate>* out) const;
    void ClampPage();
    void AddFreqBonus(std::vector<Candidate>* list) const;

    Lexicon lex_;
    PinyinLex pinyin_;
    UserDict user_;
    Config cfg_;
    bool pinyinLoaded_ = false;
    mutable bool autoPinyin_ = false;   // Merge 内根据回退结果更新

    std::wstring code_;
    std::vector<Candidate> cands_;
    size_t page_ = 0;
    size_t pageSize_ = 5;

    std::wstring phrase_;
    std::wstring phraseCode_;
};

// 全角 / 半角标点映射
bool MapFullWidthPunct(unsigned vk, bool shift, std::wstring* out);
bool MapHalfWidthPunct(unsigned vk, bool shift, std::wstring* out);
bool IsPunctKey(unsigned vk);
// 英文模式 + 全角字母数字：把 A-Z / 0-9 映射为全角字符
bool MapFullShapeChar(wchar_t ch, std::wstring* out);

}  // namespace snow
