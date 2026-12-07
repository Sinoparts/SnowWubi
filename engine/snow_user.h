// 雪翼五笔 · 用户词库（自研文本格式，原子写入，无数据库依赖）
//
// 文件：%APPDATA%\SnowWubi\user.dict.tsv
// 普通行：词<TAB>码<TAB>权重           —— 用户自造词（可删除）
// 锁定行：!<TAB>码<TAB>词1<TAB>词2    —— 该码下候选的固定顺序
// 词频行：f<TAB>词<TAB>码<TAB>次数    —— 高频词自动前移升格（不标记为自造词）
//
// 把「自造词」与「词频」分开至关重要：内置词被反复选中后只加词频，
// 不会变成"用户词"而意外出现在删除菜单里，也不会被当成可删条目。
//
// 多进程安全：所有写操作都先取 <文件>.lock 排他锁，再从磁盘重读合并，
// 最后原子替换。状态栏词库管理器改了词，输入法下一次按键会热重载。
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "snow_types.h"

namespace snow {

struct UserWord {
    std::wstring text;
    std::wstring code;
    int32_t weight = 0;
};

class UserDict {
public:
    bool Load(const std::wstring& path);
    bool Save() const;

    bool Upsert(const std::wstring& text, const std::wstring& code, int32_t weight);
    bool Remove(const std::wstring& text, const std::wstring& code);
    void Query(const std::wstring& code, std::vector<Candidate>* out) const;
    // 拼音模式：按编码前缀召回用户自造词
    void QueryPrefix(const std::wstring& prefix, std::vector<Candidate>* out) const;

    // 锁定顺序
    const std::vector<std::wstring>* LockList(const std::wstring& code) const;
    bool SetLockList(const std::wstring& code, const std::vector<std::wstring>& order);
    bool ClearLock(const std::wstring& code);

    // ---- 高频词自动前移升格 ----
    bool Bump(const std::wstring& text, const std::wstring& code, int delta = 1);
    int32_t FreqBonus(const std::wstring& text, const std::wstring& code) const;
    int32_t FreqBonusText(const std::wstring& text) const;  // 跨编码按词聚合
    bool ClearFreq();
    size_t freq_count() const { return freq_.size(); }

    // ---- 词库管理器 ----
    void ListAll(std::vector<UserWord>* out) const;
    void ListFreq(std::vector<UserWord>* out) const;
    bool ImportFile(const std::wstring& path, size_t* added);
    bool ExportFile(const std::wstring& path) const;

    // 外部（词库管理器 / 别的进程）改了文件后热重载；每按键调用，成本极低
    void RefreshIfChanged();

    size_t size() const { return items_.size(); }
    size_t lock_count() const { return locks_.size(); }
    const std::wstring& path() const { return path_; }

private:
    struct Key {
        std::wstring code;
        std::wstring text;
    };
    struct KeyHash {
        size_t operator()(const Key& k) const {
            size_t h = std::hash<std::wstring>()(k.code);
            return h * 131 + std::hash<std::wstring>()(k.text);
        }
    };
    struct KeyEq {
        bool operator()(const Key& a, const Key& b) const {
            return a.code == b.code && a.text == b.text;
        }
    };

    bool LoadInternal();
    bool SaveInternal() const;
    void UpdateStamp();

    std::unordered_map<Key, int32_t, KeyHash, KeyEq> items_;   // 自造词 -> 权重
    std::unordered_map<Key, int32_t, KeyHash, KeyEq> freq_;    // 词频记录 -> 次数
    std::unordered_map<std::wstring, std::vector<std::wstring>> locks_;
    std::wstring path_;
    unsigned long long stamp_ = 0;
};

}  // namespace snow
