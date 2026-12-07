// 雪翼五笔 · 拼音词库实现
#include "snow_pinyin.h"

#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace snow {

static std::string ToAsciiKey(const std::wstring& w) {
    std::string s;
    s.reserve(w.size());
    for (wchar_t ch : w) {
        if (ch >= L'A' && ch <= L'Z') s.push_back((char)(ch - L'A' + 'a'));
        else if (ch >= L'a' && ch <= L'z') s.push_back((char)ch);
        // 其它字符（分隔符等）忽略
    }
    return s;
}

bool PinyinLex::Load(const std::wstring& path, std::wstring* err) {
    auto fail = [&](const wchar_t* what) {
        if (err) *err = what;
        return false;
    };
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return fail(L"打不开拼音词库文件");
    LARGE_INTEGER li{};
    if (!GetFileSizeEx(f, &li) || li.QuadPart < (LONGLONG)sizeof(PyHeader)) {
        CloseHandle(f);
        return fail(L"拼音词库文件太小");
    }
    size_ = (size_t)li.QuadPart;
    data_.resize(size_);
    DWORD read = 0;
    if (!ReadFile(f, data_.data(), (DWORD)size_, &read, nullptr) || read != size_) {
        CloseHandle(f);
        data_.clear();
        return fail(L"读取拼音词库失败");
    }
    CloseHandle(f);

    base_ = data_.data();
    hdr_ = reinterpret_cast<const PyHeader*>(base_);
    if (memcmp(hdr_->magic, "SWP1", 4) != 0) return fail(L"拼音词库魔数不对");
    if (hdr_->version != 1) return fail(L"拼音词库版本不支持");
    if (hdr_->indexOff + (size_t)hdr_->entryCount * sizeof(PyEntry) > size_ ||
        hdr_->candOff + (size_t)hdr_->candCount * sizeof(PyCand) > size_ ||
        (size_t)hdr_->poolOff + hdr_->poolSize > size_ ||
        (size_t)hdr_->codeOff + hdr_->codeSize > size_) {
        return fail(L"拼音词库被截断");
    }
    BuildReverse();
    return true;
}

void PinyinLex::BuildReverse() {
    textToCode_.clear();
    textToCode_.reserve(hdr_->candCount);
    const PyEntry* es = reinterpret_cast<const PyEntry*>(base_ + hdr_->indexOff);
    const PyCand* cs = reinterpret_cast<const PyCand*>(base_ + hdr_->candOff);
    const wchar_t* pool = reinterpret_cast<const wchar_t*>(base_ + hdr_->poolOff);
    for (uint32_t i = 0; i < hdr_->entryCount; ++i) {
        size_t n = 0;
        const char* p = CodeAt(i, &n);
        if (n < 1 || n > 64) continue;
        const std::string code(p, n);
        for (uint32_t j = 0; j < es[i].count; ++j) {
            const PyCand& lc = cs[es[i].first + j];
            if (lc.textLen < 1 || lc.textLen > 64) continue;
            const std::wstring text(pool + lc.textOff / 2, lc.textLen);
            // 简拼与全拼并存时保留更长的码（全拼），标注更可读
            auto it = textToCode_.find(text);
            if (it == textToCode_.end() || code.size() > it->second.size())
                textToCode_[text] = std::wstring(code.begin(), code.end());
        }
    }
}

const char* PinyinLex::CodeAt(size_t i, size_t* len) const {
    const PyEntry* e = reinterpret_cast<const PyEntry*>(base_ + hdr_->indexOff) + i;
    if (len) *len = e->codeLen;
    return reinterpret_cast<const char*>(base_ + hdr_->codeOff + e->codeOff);
}

int PinyinLex::CmpCode(size_t i, const std::string& key) const {
    size_t n = 0;
    const char* p = CodeAt(i, &n);
    const size_t m = (std::min)(n, key.size());
    const int c = memcmp(p, key.data(), m);
    if (c != 0) return c;
    if (n == key.size()) return 0;
    return n < key.size() ? -1 : 1;
}

bool PinyinLex::StartsWith(size_t i, const std::string& key) const {
    size_t n = 0;
    const char* p = CodeAt(i, &n);
    return n >= key.size() && memcmp(p, key.data(), key.size()) == 0;
}

void PinyinLex::Query(const std::wstring& prefix, std::vector<Candidate>* out,
                      size_t limit) const {
    if (!out) return;
    out->clear();
    if (!loaded()) return;
    const std::string key = ToAsciiKey(prefix);
    if (key.empty()) return;

    // 二分找第一个 >= key 的条目
    size_t lo = 0, hi = hdr_->entryCount;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (CmpCode(mid, key) < 0) lo = mid + 1;
        else hi = mid;
    }

    const PyCand* cands = reinterpret_cast<const PyCand*>(base_ + hdr_->candOff);
    const wchar_t* pool = reinterpret_cast<const wchar_t*>(base_ + hdr_->poolOff);
    std::unordered_map<std::wstring, int32_t> best;

    // 前缀扫描有上界：短输入（如 z）会命中成千上万条，全扫会拖慢每次按键。
    // 精确条目一定排在范围最前面，配合权重加成即可保证首选正确。
    const size_t kMaxScan = 1200;
    size_t scanned = 0;
    for (size_t i = lo; i < hdr_->entryCount && scanned < kMaxScan; ++i, ++scanned) {
        if (!StartsWith(i, key)) break;      // 字典序下前缀区间是连续的
        size_t codeLen = 0;
        CodeAt(i, &codeLen);
        const bool exact = (codeLen == key.size());
        const PyEntry& e = reinterpret_cast<const PyEntry*>(base_ + hdr_->indexOff)[i];
        for (uint32_t k = 0; k < e.count; ++k) {
            const PyCand& lc = cands[e.first + k];
            std::wstring text(pool + lc.textOff / 2, lc.textLen);
            int32_t w = (int32_t)lc.weight;
            if (exact) w += 20000;                       // 精确全拼压过前缀匹配
            else w -= (int32_t)((codeLen - key.size()) * 30);  // 越接近越靠前
            auto it = best.find(text);
            if (it == best.end() || w > it->second) best[text] = w;
        }
    }

    std::vector<std::pair<int32_t, std::wstring>> ranked;
    ranked.reserve(best.size());
    for (const auto& kv : best) ranked.push_back({kv.second, kv.first});
    std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first > b.first;
        return a.second < b.second;
    });

    out->reserve((std::min)(limit, ranked.size()));
    for (size_t i = 0; i < ranked.size() && i < limit; ++i) {
        Candidate c;
        c.text = ranked[i].second;
        c.weight = ranked[i].first;
        c.fixedRank = -1;
        c.user = false;
        c.source = kSrcPinyin;
        out->push_back(std::move(c));
    }
}

bool PinyinLex::PinyinForText(const std::wstring& text, std::wstring* code) const {
    if (!loaded() || text.empty()) return false;
    auto it = textToCode_.find(text);
    if (it == textToCode_.end()) return false;
    if (code) code->assign(it->second.begin(), it->second.end());
    return true;
}

}  // namespace snow
