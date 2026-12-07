// 雪翼五笔 · 用户词库实现
#include "snow_user.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace snow {
namespace {

std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), n);
    return out;
}

std::vector<std::string> SplitTab(const std::string& line) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        size_t pos = line.find('\t', start);
        if (pos == std::string::npos) {
            parts.push_back(line.substr(start));
            break;
        }
        parts.push_back(line.substr(start, pos - start));
        start = pos + 1;
    }
    return parts;
}

std::string ReadAll(const std::wstring& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};
    LARGE_INTEGER li{};
    GetFileSizeEx(f, &li);
    std::string buf((size_t)li.QuadPart, '\0');
    DWORD read = 0;
    if (!buf.empty()) ReadFile(f, buf.data(), (DWORD)buf.size(), &read, nullptr);
    CloseHandle(f);
    buf.resize(read);
    return buf;
}

bool WriteAll(const std::wstring& path, const std::string& data) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    const BOOL ok = WriteFile(f, data.data(), (DWORD)data.size(), &w, nullptr);
    FlushFileBuffers(f);
    CloseHandle(f);
    if (!ok || w != data.size()) { DeleteFileW(path.c_str()); return false; }
    return true;
}

// 跨进程排他锁：创建 <词库>.lock 且不允许共享。
// FILE_FLAG_DELETE_ON_CLOSE 保证进程崩溃时系统也会删掉锁文件。
class FileLock {
public:
    explicit FileLock(const std::wstring& path) : path_(path) {
        for (int i = 0; i < 200; ++i) {
            h_ = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
            if (h_ != INVALID_HANDLE_VALUE) return;
            if (GetLastError() != ERROR_SHARING_VIOLATION) return;
            Sleep(5);
        }
    }
    ~FileLock() {
        if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
    }
    bool ok() const { return h_ != INVALID_HANDLE_VALUE; }

private:
    std::wstring path_;
    HANDLE h_ = INVALID_HANDLE_VALUE;
};

constexpr int32_t kFreqStep = 120;      // 每被选中一次，排序权重 +120
constexpr int32_t kFreqCap = 200;       // 最多累计 200 次

}  // namespace

bool UserDict::Load(const std::wstring& path) {
    path_ = path;
    const bool ok = LoadInternal();
    UpdateStamp();
    return ok;
}

void UserDict::UpdateStamp() {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (path_.empty() ||
        !GetFileAttributesExW(path_.c_str(), GetFileExInfoStandard, &fad)) {
        stamp_ = 0;
        return;
    }
    stamp_ = ((unsigned long long)fad.ftLastWriteTime.dwHighDateTime << 32) |
             fad.ftLastWriteTime.dwLowDateTime;
}

bool UserDict::LoadInternal() {
    items_.clear();
    freq_.clear();
    locks_.clear();
    if (path_.empty()) return true;

    HANDLE f = CreateFileW(path_.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return true;  // 不存在 = 空词库

    LARGE_INTEGER li{};
    GetFileSizeEx(f, &li);
    std::string buf(static_cast<size_t>(li.QuadPart), '\0');
    DWORD read = 0;
    if (!buf.empty()) ReadFile(f, buf.data(), (DWORD)buf.size(), &read, nullptr);
    CloseHandle(f);
    buf.resize(read);

    size_t start = 0;
    while (start < buf.size()) {
        size_t nl = buf.find('\n', start);
        std::string line = buf.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        start = (nl == std::string::npos) ? buf.size() : nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;

        auto p = SplitTab(line);
        if (!p.empty() && p[0] == "!") {              // 锁定行
            if (p.size() < 3) continue;
            std::vector<std::wstring> order;
            for (size_t i = 2; i < p.size(); ++i) {
                if (!p[i].empty()) order.push_back(Utf8ToWide(p[i]));
            }
            if (!order.empty()) locks_[Utf8ToWide(p[1])] = std::move(order);
            continue;
        }
        if (!p.empty() && p[0] == "f") {              // 词频行
            if (p.size() < 4) continue;
            std::wstring text = Utf8ToWide(p[1]);
            std::wstring code = Utf8ToWide(p[2]);
            if (text.empty() || code.empty()) continue;
            int32_t n = std::atoi(p[3].c_str());
            if (n < 0) n = 0;
            if (n > kFreqCap) n = kFreqCap;
            freq_[Key{code, text}] = n;
            continue;
        }
        if (p.size() < 3) continue;
        std::wstring text = Utf8ToWide(p[0]);
        std::wstring code = Utf8ToWide(p[1]);
        if (text.empty() || code.empty()) continue;
        items_[Key{code, text}] = std::atoi(p[2].c_str());
    }
    return true;
}

bool UserDict::SaveInternal() const {
    if (path_.empty()) return false;

    std::string out = "# SnowWubi 用户词库 v3  制表符分隔\n";
    out += "# 普通行：词\\t码\\t权重   锁定行：!\\t码\\t词1\\t词2   词频行：f\\t词\\t码\\t次数\n";
    char num[32];
    for (const auto& kv : items_) {
        out += WideToUtf8(kv.first.text);
        out += '\t';
        out += WideToUtf8(kv.first.code);
        std::snprintf(num, sizeof num, "\t%d\n", kv.second);
        out += num;
    }
    for (const auto& kv : locks_) {
        out += "!\t";
        out += WideToUtf8(kv.first);
        for (const auto& t : kv.second) {
            out += '\t';
            out += WideToUtf8(t);
        }
        out += '\n';
    }
    for (const auto& kv : freq_) {
        out += "f\t";
        out += WideToUtf8(kv.first.text);
        out += '\t';
        out += WideToUtf8(kv.first.code);
        std::snprintf(num, sizeof num, "\t%d\n", kv.second);
        out += num;
    }

    const std::wstring tmp = path_ + L".tmp";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(f, out.data(), (DWORD)out.size(), &written, nullptr);
    FlushFileBuffers(f);
    CloseHandle(f);
    if (!ok || written != out.size()) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), path_.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

bool UserDict::Save() const {
    if (path_.empty()) return false;
    FileLock lk(path_ + L".lock");
    return SaveInternal();
}

void UserDict::RefreshIfChanged() {
    if (path_.empty()) return;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path_.c_str(), GetFileExInfoStandard, &fad)) return;
    const unsigned long long now =
        ((unsigned long long)fad.ftLastWriteTime.dwHighDateTime << 32) |
        fad.ftLastWriteTime.dwLowDateTime;
    if (now == stamp_) return;
    stamp_ = now;
    LoadInternal();
}

bool UserDict::Upsert(const std::wstring& text, const std::wstring& code, int32_t weight) {
    if (text.empty() || code.empty() || path_.empty()) return false;
    FileLock lk(path_ + L".lock");
    LoadInternal();                       // 合并其他进程的最新改动
    auto it = items_.find(Key{code, text});
    if (it != items_.end()) {
        if (weight > it->second) it->second = weight;
    } else {
        items_[Key{code, text}] = weight;
    }
    const bool ok = SaveInternal();
    UpdateStamp();
    return ok;
}

bool UserDict::Remove(const std::wstring& text, const std::wstring& code) {
    if (path_.empty()) return false;
    FileLock lk(path_ + L".lock");
    LoadInternal();
    if (items_.erase(Key{code, text}) == 0) return false;
    auto lk2 = locks_.find(code);
    if (lk2 != locks_.end()) {
        auto& v = lk2->second;
        v.erase(std::remove(v.begin(), v.end(), text), v.end());
    }
    const bool ok = SaveInternal();
    UpdateStamp();
    return ok;
}

void UserDict::Query(const std::wstring& code, std::vector<Candidate>* out) const {
    if (!out) return;
    for (const auto& kv : items_) {
        if (kv.first.code != code) continue;
        Candidate c;
        c.text = kv.first.text;
        c.weight = kv.second;
        c.user = true;
        c.fixedRank = -1;
        out->push_back(std::move(c));
    }
}

void UserDict::QueryPrefix(const std::wstring& prefix, std::vector<Candidate>* out) const {
    if (!out || prefix.empty()) return;
    for (const auto& kv : items_) {
        const std::wstring& code = kv.first.code;
        if (code.size() < prefix.size()) continue;
        bool match = true;
        for (size_t i = 0; i < prefix.size(); ++i) {
            if (code[i] != prefix[i]) { match = false; break; }
        }
        if (!match) continue;
        Candidate c;
        c.text = kv.first.text;
        c.weight = kv.second;
        c.user = true;
        c.fixedRank = -1;
        out->push_back(std::move(c));
    }
}

const std::vector<std::wstring>* UserDict::LockList(const std::wstring& code) const {
    auto it = locks_.find(code);
    return it == locks_.end() ? nullptr : &it->second;
}

bool UserDict::SetLockList(const std::wstring& code, const std::vector<std::wstring>& order) {
    if (path_.empty()) return false;
    FileLock lk(path_ + L".lock");
    LoadInternal();
    if (order.empty()) locks_.erase(code);
    else locks_[code] = order;
    const bool ok = SaveInternal();
    UpdateStamp();
    return ok;
}

bool UserDict::ClearLock(const std::wstring& code) {
    if (path_.empty()) return false;
    FileLock lk(path_ + L".lock");
    LoadInternal();
    if (locks_.erase(code) == 0) return true;
    const bool ok = SaveInternal();
    UpdateStamp();
    return ok;
}

bool UserDict::Bump(const std::wstring& text, const std::wstring& code, int delta) {
    if (text.empty() || code.empty() || path_.empty()) return false;
    FileLock lk(path_ + L".lock");
    LoadInternal();
    Key k{code, text};
    int32_t n = 0;
    auto it = freq_.find(k);
    if (it != freq_.end()) n = it->second;
    n += delta;
    if (n < 0) n = 0;
    if (n > kFreqCap) n = kFreqCap;
    freq_[k] = n;
    const bool ok = SaveInternal();
    UpdateStamp();
    return ok;
}

int32_t UserDict::FreqBonus(const std::wstring& text, const std::wstring& code) const {
    auto it = freq_.find(Key{code, text});
    if (it == freq_.end()) return 0;
    return it->second * kFreqStep;
}

int32_t UserDict::FreqBonusText(const std::wstring& text) const {
    int32_t total = 0;
    for (const auto& kv : freq_) {
        if (kv.first.text == text) total += kv.second;
    }
    if (total > kFreqCap) total = kFreqCap;
    return total * kFreqStep;
}

bool UserDict::ClearFreq() {
    if (path_.empty()) return false;
    FileLock lk(path_ + L".lock");
    LoadInternal();
    if (freq_.empty()) return true;
    freq_.clear();
    const bool ok = SaveInternal();
    UpdateStamp();
    return ok;
}

void UserDict::ListAll(std::vector<UserWord>* out) const {
    if (!out) return;
    out->clear();
    for (const auto& kv : items_) out->push_back({kv.first.text, kv.first.code, kv.second});
    std::sort(out->begin(), out->end(), [](const UserWord& a, const UserWord& b) {
        if (a.code != b.code) return a.code < b.code;
        return a.text < b.text;
    });
}

void UserDict::ListFreq(std::vector<UserWord>* out) const {
    if (!out) return;
    out->clear();
    for (const auto& kv : freq_) out->push_back({kv.first.text, kv.first.code, kv.second});
    std::sort(out->begin(), out->end(), [](const UserWord& a, const UserWord& b) {
        return a.weight > b.weight;
    });
}

bool UserDict::ImportFile(const std::wstring& path, size_t* added) {
    if (path_.empty()) return false;
    const std::string buf = ReadAll(path);
    if (buf.empty()) return false;
    FileLock lk(path_ + L".lock");
    LoadInternal();
    size_t n = 0;
    size_t start = 0;
    while (start < buf.size()) {
        size_t nl = buf.find('\n', start);
        std::string line = buf.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        start = (nl == std::string::npos) ? buf.size() : nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#' || line[0] == '!' || line[0] == 'f') continue;
        auto p = SplitTab(line);
        if (p.size() < 2) continue;
        std::wstring text = Utf8ToWide(p[0]);
        std::wstring code = Utf8ToWide(p[1]);
        if (text.empty() || code.empty()) continue;
        int32_t w = p.size() >= 3 ? std::atoi(p[2].c_str()) : 12000;
        if (w <= 0) w = 12000;
        items_[Key{code, text}] = w;
        ++n;
    }
    const bool ok = SaveInternal();
    UpdateStamp();
    if (added) *added = n;
    return ok;
}

bool UserDict::ExportFile(const std::wstring& path) const {
    std::string out = "# SnowWubi 用户词库导出\n# 词\\t码\\t权重\n";
    char num[32];
    std::vector<UserWord> list;
    ListAll(&list);
    for (const auto& w : list) {
        out += WideToUtf8(w.text) + "\t" + WideToUtf8(w.code);
        std::snprintf(num, sizeof num, "\t%d\n", w.weight);
        out += num;
    }
    return WriteAll(path, out);
}

}  // namespace snow
