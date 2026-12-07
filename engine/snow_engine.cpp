// 雪翼五笔 · 输入状态机实现（v1.2：三模式 / 自动转拼音 / 动态调频 / 四码选单）
#include "snow_engine.h"

#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace snow {
namespace {

constexpr int32_t kUserWeightFloor = 12000;  // 用户自造词默认压过内置词
constexpr int32_t kNewWordWeight   = 60000;  // v1.3：新编入的词直接高频置顶
constexpr int32_t kNewWordFreq     = 200;    // 写满词频记录，跨会话保持首位
constexpr int32_t kMixWubiBoost    = 3000;   // 混输时五笔候选优先于拼音
constexpr int32_t kAutoPyBoost     = 5000;   // 自动转拼音结果的加权
constexpr size_t  kMixPinyinMinLen = 4;      // 混输 1–3 码只看五笔，四码起才放行拼音

int SourceRank(int source) {
    if (source == kSrcUser) return 0;
    if (source == kSrcWubi) return 1;
    return 2;
}

int LockIndex(const std::vector<std::wstring>* order, const std::wstring& text) {
    if (!order) return -1;
    for (size_t i = 0; i < order->size(); ++i) {
        if ((*order)[i] == text) return static_cast<int>(i);
    }
    return -1;
}

struct PunctRule {
    unsigned vk;
    bool shift;
    const wchar_t* text;
};

// 全角标点表。数字键仅在按住 Shift 时映射到全角符号，裸数字保持半角直通。
const PunctRule kPunct[] = {
    {0xBA, false, L"；"},  {0xBB, false, L"＝"},  {0xBC, false, L"，"},
    {0xBD, false, L"－"},  {0xBE, false, L"。"},  {0xBF, false, L"、"},
    {0xC0, false, L"·"},   {0xDB, false, L"【"},  {0xDC, false, L"、"},
    {0xDD, false, L"】"},  {0xDE, false, L"’"},  {0xE2, false, L"、"},
    {0xBA, true,  L"："},  {0xBB, true,  L"＋"},  {0xBC, true,  L"《"},
    {0xBD, true,  L"——"}, {0xBE, true,  L"》"},  {0xBF, true,  L"？"},
    {0xC0, true,  L"～"},  {0xDB, true,  L"『"},  {0xDC, true,  L"｜"},
    {0xDD, true,  L"』"},  {0xDE, true,  L"”"},  {0xE2, true,  L"｜"},
    {0x31, true,  L"！"},  {0x32, true,  L"＠"},  {0x33, true,  L"＃"},
    {0x34, true,  L"￥"},  {0x35, true,  L"％"},  {0x36, true,  L"……"},
    {0x37, true,  L"＆"},  {0x38, true,  L"＊"},  {0x39, true,  L"（"},
    {0x30, true,  L"）"},
};

// 半角标点表：与全角表一一对应，半角模式下由输入法显式输出 ASCII 字符，
// 不受用户键盘布局（OEM 键位差异）影响。裸数字不在此表，保持直通。
const PunctRule kHalfPunct[] = {
    {0xBA, false, L";"},  {0xBB, false, L"="},  {0xBC, false, L","},
    {0xBD, false, L"-"},  {0xBE, false, L"."},  {0xBF, false, L"/"},
    {0xC0, false, L"`"},  {0xDB, false, L"["},  {0xDC, false, L"\\"},
    {0xDD, false, L"]"},  {0xDE, false, L"'"},  {0xE2, false, L"\\"},
    {0xBA, true,  L":"},  {0xBB, true,  L"+"},  {0xBC, true,  L"<"},
    {0xBD, true,  L"_"},  {0xBE, true,  L">"},  {0xBF, true,  L"?"},
    {0xC0, true,  L"~"},  {0xDB, true,  L"{"},  {0xDC, true,  L"|"},
    {0xDD, true,  L"}"},  {0xDE, true,  L"\""}, {0xE2, true,  L"|"},
    {0x31, true,  L"!"},  {0x32, true,  L"@"},  {0x33, true,  L"#"},
    {0x34, true,  L"$"},  {0x35, true,  L"%"},  {0x36, true,  L"^"},
    {0x37, true,  L"&"},  {0x38, true,  L"*"},  {0x39, true,  L"("},
    {0x30, true,  L")"},
};

template <size_t N>
bool LookupPunct(const PunctRule (&table)[N], unsigned vk, bool shift,
                 std::wstring* out) {
    for (const auto& r : table) {
        if (r.vk == vk && r.shift == shift) {
            if (out) *out = r.text;
            return true;
        }
    }
    return false;
}

}  // namespace

bool IsPunctKey(unsigned vk) {
    return LookupPunct(kPunct, vk, false, nullptr) ||
           LookupPunct(kPunct, vk, true, nullptr);
}

bool MapFullWidthPunct(unsigned vk, bool shift, std::wstring* out) {
    return LookupPunct(kPunct, vk, shift, out);
}

bool MapHalfWidthPunct(unsigned vk, bool shift, std::wstring* out) {
    return LookupPunct(kHalfPunct, vk, shift, out);
}

bool MapFullShapeChar(wchar_t ch, std::wstring* out) {
    wchar_t mapped = 0;
    if (ch >= L'A' && ch <= L'Z') mapped = (wchar_t)(0xFF21 + (ch - L'A'));
    else if (ch >= L'a' && ch <= L'z') mapped = (wchar_t)(0xFF41 + (ch - L'a'));
    else if (ch >= L'0' && ch <= L'9') mapped = (wchar_t)(0xFF10 + (ch - L'0'));
    else if (ch == L' ') mapped = 0x3000;
    if (!mapped) return false;
    if (out) *out = std::wstring(1, mapped);
    return true;
}

bool Engine::Init(const std::wstring& lexPath, const std::wstring& pyPath,
                  const std::wstring& userPath, std::wstring* err) {
    if (!lex_.Load(lexPath, err)) return false;
    if (!user_.Load(userPath)) {
        if (err) *err = L"读用户词库失败";
        return false;
    }
    // 拼音词库是可选增强：缺失时只影响拼音/混输模式，五笔照常可用
    std::wstring pyErr;
    pinyinLoaded_ = pinyin_.Load(pyPath, &pyErr);
    if (!pinyinLoaded_ && err && err->empty()) {
        *err = L"拼音词库未加载（" + pyErr + L"），拼音模式不可用";
    }
    return true;
}

bool Engine::Init(const std::wstring& lexPath, const std::wstring& userPath,
                  std::wstring* err) {
    return Init(lexPath, L"", userPath, err);
}

void Engine::SetConfig(const Config& c) {
    // 配置没变就直接返回：每次按键都会调用这里，不能无条件 Refresh，
    // 否则翻到第二页后 TestKeyDown 会把页码重置回第一页。
    if (memcmp(&c, &cfg_, sizeof(Config)) == 0) return;
    const bool modeChanged = (c.mode != cfg_.mode);
    cfg_ = c;
    pageSize_ = (size_t)c.pageSize < 1 ? 1 : (size_t)c.pageSize;
    maxCodeLen = (size_t)c.maxCodeLen();
    if (modeChanged || code_.size() > maxCodeLen) Reset();
    else Refresh();
}

void Engine::Reset() {
    code_.clear();
    cands_.clear();
    page_ = 0;
    autoPinyin_ = false;
}

void Engine::AddFreqBonus(std::vector<Candidate>* list) const {
    if (!cfg_.freqAdjust) return;
    for (auto& c : *list) c.weight += user_.FreqBonusText(c.text);
}

void Engine::Merge(std::vector<Candidate>* out) const {
    out->clear();
    autoPinyin_ = false;
    const int mode = cfg_.mode;

    // ---- 1. 五笔查表（五笔 / 混输）----
    if (mode == kModeWubi || mode == kModeMix) {
        lex_.Query(code_, out);
    }

    // ---- 2. 五笔打不出单词 → 自动转拼音 ----
    // 触发条件：五笔模式、四码、五笔零候选、用户开启、拼音词库可用。
    // 把这四码当作拼音前缀查询，结果加权排在前面，并置提示位。
    if (mode == kModeWubi && cfg_.autoPinyin && pinyinLoaded_ &&
        code_.size() >= 4 && out->empty()) {
        std::vector<Candidate> py;
        pinyin_.Query(code_, &py, 40);
        for (auto& c : py) c.weight += kAutoPyBoost;
        out->insert(out->end(), py.begin(), py.end());
        autoPinyin_ = !py.empty();
    }

    // ---- 3. 拼音查询（ABC 拼音 / 混输）----
    const bool pinyinAllowed = mode == kModePinyin ||
        (mode == kModeMix && code_.size() >= kMixPinyinMinLen);
    if (pinyinAllowed && pinyinLoaded_) {
        std::vector<Candidate> py;
        pinyin_.Query(code_, &py, mode == kModeMix ? 30 : 60);
        if (mode == kModeMix) {
            for (auto& c : py) c.weight += kMixWubiBoost;
        }
        out->insert(out->end(), py.begin(), py.end());
    }

    // ---- 4. 合并用户自造词（同名覆盖内置词）----
    std::vector<Candidate> mine;
    user_.Query(code_, &mine);
    if (mode != kModeWubi) {
        std::vector<Candidate> pre;
        user_.QueryPrefix(code_, &pre);
        mine.insert(mine.end(), pre.begin(), pre.end());
    }
    std::unordered_map<std::wstring, size_t> index;
    for (size_t i = 0; i < out->size(); ++i) index[(*out)[i].text] = i;
    for (auto& c : mine) {
        c.source = kSrcUser;
        if (c.weight < kUserWeightFloor) c.weight = kUserWeightFloor;
        auto it = index.find(c.text);
        if (it != index.end()) {
            (*out)[it->second] = c;
        } else {
            index[c.text] = out->size();
            out->push_back(c);
        }
    }

    // ---- 5. 高频词自动前移升格 ----
    AddFreqBonus(out);

    // ---- 6. 锁定序 / 权重序 ----
    const std::vector<std::wstring>* lock = user_.LockList(code_);
    if (lock) {
        std::vector<std::pair<int, size_t>> ranked;
        ranked.reserve(out->size());
        for (size_t i = 0; i < out->size(); ++i) {
            const int pos = LockIndex(lock, (*out)[i].text);
            ranked.push_back({pos < 0 ? 1000 : pos, i});
            (*out)[i].fixedRank = pos;
        }
        std::sort(ranked.begin(), ranked.end(), [&](const auto& a, const auto& b) {
            if (a.first != b.first) return a.first < b.first;
            const Candidate& x = (*out)[a.second];
            const Candidate& y = (*out)[b.second];
            if (x.weight != y.weight) return x.weight > y.weight;
            const int rx = SourceRank(x.source), ry = SourceRank(y.source);
            if (rx != ry) return rx < ry;
            return x.text < y.text;
        });
        std::vector<Candidate> sorted;
        sorted.reserve(out->size());
        for (const auto& r : ranked) sorted.push_back((*out)[r.second]);
        *out = std::move(sorted);
        return;
    }

    std::sort(out->begin(), out->end(), [](const Candidate& a, const Candidate& b) {
        // v1.3 混输硬优先级：用户新词 > 五笔 > 拼音；
        // 组内在按权重排，保证「五笔优先」不被拼音的高权重挤掉。
        const int ra = SourceRank(a.source), rb = SourceRank(b.source);
        if (ra != rb) return ra < rb;
        if (a.weight != b.weight) return a.weight > b.weight;
        return a.text < b.text;
    });
}

void Engine::Refresh() {
    if (code_.empty()) {
        cands_.clear();
        page_ = 0;
        autoPinyin_ = false;
        return;
    }
    Merge(&cands_);
    page_ = 0;
}

// ------------------------------------------------------------------ 分页

size_t Engine::pageCount() const {
    if (cands_.empty()) return 1;
    return (cands_.size() + pageSize_ - 1) / pageSize_;
}

size_t Engine::pageBegin() const {
    if (cands_.empty()) return 0;
    return (std::min)(page_, pageCount() - 1) * pageSize_;
}

size_t Engine::pageLen() const {
    if (cands_.empty()) return 0;
    const size_t begin = pageBegin();
    return (std::min)(pageSize_, cands_.size() - begin);
}

bool Engine::TurnPage(int delta) {
    const long long target = static_cast<long long>(page_) + delta;
    if (target < 0 || target >= static_cast<long long>(pageCount())) return false;
    page_ = static_cast<size_t>(target);
    return true;
}

bool Engine::GotoPage(size_t p) {
    if (p >= pageCount()) return false;
    if (p == page_) return true;
    page_ = static_cast<size_t>(p);
    return true;
}

void Engine::ClampPage() {
    if (page_ >= pageCount()) page_ = pageCount() - 1;
}

// ------------------------------------------------------------------ 输入

bool Engine::HandleChar(wchar_t ch, std::wstring* commit, bool allowAutoCommit) {
    if (commit) commit->clear();
    if (!cfg_.codeChar(ch)) return false;
    if (code_.size() >= maxCodeLen) return false;

    code_.push_back(ch);
    Refresh();

    // 四码唯一自动上屏（极点五笔习惯）。开启「四码弹出选单」时不自动上屏，
    // 让用户有机会对候选做置顶 / 删除 / 锁定等词语管理操作。
    if (allowAutoCommit && cfg_.mode == kModeWubi && !cfg_.fourCodeMenu &&
        code_.size() == 4 && cands_.size() == 1) {
        const std::wstring text = cands_.front().text;
        if (cfg_.freqAdjust) user_.Bump(text, code_);
        if (commit) *commit = text;
        Reset();
        return true;
    }
    return true;
}

bool Engine::fourCodeMenuActive() const {
    return cfg_.fourCodeMenu && cfg_.mode == kModeWubi &&
           code_.size() == 4 && !cands_.empty();
}

bool Engine::Backspace() {
    if (code_.empty()) return false;
    code_.pop_back();
    Refresh();
    return true;
}

bool Engine::Select(size_t idx, std::wstring* commit) {
    const size_t at = pageBegin() + idx;
    if (idx >= pageLen() || at >= cands_.size()) return false;
    const std::wstring text = cands_[at].text;
    const std::wstring code = code_;
    if (cfg_.freqAdjust) user_.Bump(text, code);   // 高频词自动前移升格
    if (commit) *commit = text;
    Reset();
    return true;
}

// ------------------------------------------------------------------ 造词

bool Engine::AddPhraseSegment(size_t idx) {
    const size_t at = pageBegin() + idx;
    if (idx >= pageLen() || at >= cands_.size()) return false;
    if (code_.empty()) return false;

    phrase_ += cands_[at].text;
    phraseCode_ += code_;
    Reset();
    return true;
}

bool Engine::FinishPhrase(std::wstring* text, std::wstring* code, bool* saved) {
    if (phrase_.empty()) return false;
    const std::wstring out = phrase_;
    std::wstring c = phraseCode_;
    if (c.size() > maxCodeLen) c.resize(maxCodeLen);

    if (c.empty()) c = lex_.EncodeWord(out);
    bool ok = false;
    if (out.size() >= 2 && !c.empty()) {
        ok = user_.Upsert(out, c, kNewWordWeight);
        if (ok && cfg_.freqAdjust) user_.Bump(out, c, kNewWordFreq);
    }

    if (text) *text = out;
    if (code) *code = c;
    if (saved) *saved = ok;
    phrase_.clear();
    phraseCode_.clear();
    return true;
}

void Engine::CancelPhrase() {
    phrase_.clear();
    phraseCode_.clear();
}

// ------------------------------------------------------------------ 词库

bool Engine::AddUserWord(const std::wstring& text, const std::wstring& code) {
    if (text.empty()) return false;
    // v1.3：编码留空时按五笔词组规则自动生成；新词写入即高频置顶。
    std::wstring c = code;
    if (c.empty()) c = lex_.EncodeWord(text);
    if (c.empty()) return false;
    const bool ok = user_.Upsert(text, c, kNewWordWeight);
    if (ok && cfg_.freqAdjust) user_.Bump(text, c, kNewWordFreq);
    Refresh();
    return ok;
}

std::wstring Engine::WubiFor(const std::wstring& text) const {
    std::wstring code;
    if (lex_.CodeForText(text, &code) && !code.empty()) return code;
    return lex_.EncodeWord(text);
}

std::wstring Engine::PinyinFor(const std::wstring& text) const {
    std::wstring code;
    return pinyin_.PinyinForText(text, &code) ? code : L"";
}

bool Engine::RemoveCandidate(const Candidate& cand) {
    if (!cand.user) return false;  // 内置词不可删
    const std::wstring code = code_;
    const bool ok = user_.Remove(cand.text, code);
    Refresh();
    return ok;
}

bool Engine::FixCandidate(const std::wstring& text, const std::wstring& code) {
    std::vector<Candidate> list;
    Merge(&list);
    bool found = false;
    for (const auto& c : list) {
        if (c.text == text) { found = true; break; }
    }
    if (!found) return false;

    std::vector<std::wstring> order;
    order.push_back(text);
    for (const auto& c : list) {
        if (c.text != text) order.push_back(c.text);
    }
    user_.SetLockList(code, order);
    Refresh();
    return true;
}

bool Engine::ClearFix(const std::wstring& text, const std::wstring& code) {
    (void)text;
    const bool ok = user_.ClearLock(code);
    Refresh();
    return ok;
}

bool Engine::MoveCandidate(const std::wstring& text, const std::wstring& code, int delta) {
    std::vector<Candidate> list;
    Merge(&list);
    std::vector<std::wstring> order;
    order.reserve(list.size());
    for (const auto& c : list) order.push_back(c.text);

    size_t idx = order.size();
    for (size_t i = 0; i < order.size(); ++i) {
        if (order[i] == text) { idx = i; break; }
    }
    if (idx == order.size()) return false;
    const int target = static_cast<int>(idx) + delta;
    if (target < 0 || target >= static_cast<int>(order.size())) return false;
    std::swap(order[idx], order[target]);

    user_.SetLockList(code, order);
    Refresh();
    return true;
}

}  // namespace snow
