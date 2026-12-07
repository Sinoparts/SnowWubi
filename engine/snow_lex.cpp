#include "snow_lex.h"

#include <algorithm>

namespace snow {
namespace {

// CodeKey 的逆运算：从 32 位键还原 a-y 编码（1–4 位）
std::string DecodeKey(uint32_t key) {
    int n = (int)(key >> 20);
    if (n < 1) n = 1;
    if (n > 4) n = 4;
    uint32_t v = key & 0xFFFFF;
    if (n < 4) v >>= (5 * (4 - n));
    std::string code;
    code.reserve(n);
    for (int i = 0; i < n; ++i) {
        const uint32_t x = (v >> (5 * (n - 1 - i))) & 0x1F;
        code.push_back((char)('a' + (x < 26 ? x : 0)));
    }
    return code;
}

}  // namespace

Lexicon::~Lexicon() = default;

bool Lexicon::Load(const std::wstring& path, std::wstring* err) {
    auto fail = [&](const wchar_t* what) {
        if (err) *err = what;
        return false;
    };

    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return fail(L"打不开词库文件");

    LARGE_INTEGER li{};
    if (!GetFileSizeEx(file, &li) || li.QuadPart < (LONGLONG)sizeof(LexHeader)) {
        CloseHandle(file);
        return fail(L"词库文件太小");
    }
    size_ = static_cast<size_t>(li.QuadPart);

    data_.resize(size_);
    DWORD read = 0;
    if (!ReadFile(file, data_.data(), (DWORD)size_, &read, nullptr) || read != size_) {
        CloseHandle(file);
        data_.clear();
        return fail(L"读取词库失败");
    }
    CloseHandle(file);   // 读完全部进内存，不再占用文件

    base_ = data_.data();
    hdr_ = reinterpret_cast<const LexHeader*>(base_);
    if (memcmp(hdr_->magic, "SWX1", 4) != 0) return fail(L"词库魔数不对");
    if (hdr_->version != 1) return fail(L"词库版本不支持");

    const size_t need = hdr_->poolOff + hdr_->poolSize;
    if (need > size_) return fail(L"词库被截断");
    if (hdr_->indexOff + (size_t)hdr_->entryCount * sizeof(LexEntry) > size_)
        return fail(L"索引区越界");
    if (hdr_->candOff + (size_t)hdr_->candCount * sizeof(LexCand) > size_)
        return fail(L"候选区越界");
    BuildReverse();
    return true;
}

void Lexicon::BuildReverse() {
    textToCode_.clear();
    charToCode_.clear();
    textToCode_.reserve(hdr_->candCount);
    const LexEntry* es = entries();
    const LexCand* cs = cands();
    const wchar_t* p = pool();
    for (uint32_t i = 0; i < hdr_->entryCount; ++i) {
        const std::string code = DecodeKey(es[i].key);
        std::wstring wcode(code.begin(), code.end());
        for (uint32_t j = 0; j < es[i].count; ++j) {
            const LexCand& lc = cs[es[i].first + j];
            if (lc.textLen < 1 || lc.textLen > 64) continue;
            const std::wstring text(p + lc.textOff / 2, lc.textLen);
            // 同一个词可能有多个码，保留最短的（最常用）
            auto it = textToCode_.find(text);
            if (it == textToCode_.end() || wcode.size() < it->second.size())
                textToCode_[text] = wcode;
            if (text.size() == 1) {
                auto ci = charToCode_.find(text[0]);
                if (ci == charToCode_.end() || wcode.size() < ci->second.size())
                    charToCode_[text[0]] = wcode;
            }
        }
    }
}

const LexEntry* Lexicon::entries() const {
    return reinterpret_cast<const LexEntry*>(base_ + hdr_->indexOff);
}
const LexCand* Lexicon::cands() const {
    return reinterpret_cast<const LexCand*>(base_ + hdr_->candOff);
}
const wchar_t* Lexicon::pool() const {
    return reinterpret_cast<const wchar_t*>(base_ + hdr_->poolOff);
}

const LexEntry* Lexicon::Find(uint32_t key) const {
    size_t lo = 0, hi = hdr_->entryCount;
    const LexEntry* e = entries();
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (e[mid].key == key) return &e[mid];
        if (e[mid].key < key)
            lo = mid + 1;
        else
            hi = mid;
    }
    return nullptr;
}

void Lexicon::Query(const std::wstring& code, std::vector<Candidate>* out) const {
    if (!loaded() || !out) return;
    out->clear();
    const LexEntry* e = Find(CodeKey(code));
    if (!e) return;
    const LexCand* c = cands();
    const wchar_t* p = pool();
    out->reserve(e->count);
    for (uint32_t i = 0; i < e->count; ++i) {
        const LexCand& lc = c[e->first + i];
        Candidate cand;
        cand.text.assign(p + lc.textOff / 2, lc.textLen);
        cand.weight = static_cast<int32_t>(lc.weight);
        cand.source = kSrcWubi;
        out->push_back(std::move(cand));
    }
}

bool Lexicon::CodeForText(const std::wstring& text, std::wstring* code) const {
    if (!loaded() || text.empty()) return false;
    auto it = textToCode_.find(text);
    if (it == textToCode_.end()) return false;
    if (code) *code = it->second;
    return true;
}

bool Lexicon::CodeForChar(wchar_t ch, std::wstring* code) const {
    if (!loaded()) return false;
    auto it = charToCode_.find(ch);
    if (it == charToCode_.end()) return false;
    if (code) *code = it->second;
    return true;
}

std::wstring Lexicon::EncodeWord(const std::wstring& text) const {
    if (!loaded() || text.empty()) return L"";
    const size_t n = text.size();
    if (n == 1) {
        std::wstring c;
        return CodeForChar(text[0], &c) ? c : L"";
    }
    if (n == 2) {
        std::wstring a, b;
        if (!CodeForChar(text[0], &a) || !CodeForChar(text[1], &b)) return L"";
        const std::wstring p = a.substr(0, (std::min)((size_t)2, a.size()));
        const std::wstring q = b.substr(0, (std::min)((size_t)2, b.size()));
        return (p + q).substr(0, 4);
    }
    if (n == 3) {
        std::wstring a, b, c;
        if (!CodeForChar(text[0], &a) || !CodeForChar(text[1], &b) ||
            !CodeForChar(text[2], &c)) return L"";
        std::wstring out;
        if (!a.empty()) out += a[0];
        if (!b.empty()) out += b[0];
        out += c.substr(0, (std::min)((size_t)2, c.size()));
        return out.substr(0, 4);
    }
    std::wstring out;
    for (size_t i = 0; i < 3; ++i) {
        std::wstring c;
        if (!CodeForChar(text[i], &c) || c.empty()) return L"";
        out += c[0];
    }
    std::wstring last;
    if (!CodeForChar(text[n - 1], &last) || last.empty()) return L"";
    out += last[0];
    return out.substr(0, 4);
}

}  // namespace snow
