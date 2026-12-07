// 雪翼五笔 · 候选窗（自绘，含右键菜单）
//
// 不依赖任何 UI 框架，只用 Win32 + GDI。窗口是 WS_EX_NOACTIVATE 的置顶工具窗，
// 因此点击候选不会把焦点从应用抢走，可以在鼠标消息里直接操作 TSF 编辑会话。
#pragma once

#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace snow {

struct CandEntry {
    std::wstring text;
    std::wstring tag;     // v1.3 右侧反查标注：五笔 xxxx / 拼音 xxxx
    bool user = false;    // 来自用户词库
    bool fixed = false;   // 已被锁定排序
};

struct CandView {
    std::vector<CandEntry> items;   // 当前页
    std::wstring code;              // 当前编码
    std::wstring preedit;           // 造词缓冲里的已选文字
    std::wstring hint;              // 右下角提示，如「造词中 按回车完成」
    size_t pageIndex = 0;           // 0 起
    size_t pageCount = 1;
};

struct MenuItem {
    int cmd = 0;
    std::wstring text;
    bool enabled = true;
    bool separator = false;
};

// 菜单/命令编号（与文本服务约定）
enum CandCmd : int {
    kCmdNone = 0,
    kCmdFix = 1,        // 置顶并锁定
    kCmdUp = 2,         // 上移一位
    kCmdDown = 3,       // 下移一位
    kCmdDelete = 4,     // 删除用户词
    kCmdResetOrder = 5, // 恢复默认顺序
    kCmdPrevPage = 6,
    kCmdNextPage = 7,
    kCmdFeedback = 8,   // 反馈与关于
    kCmdCheckUpdate = 9,
    kCmdDictManager = 10, // 词库 / 新词管理（交给状态栏窗口）
};

class CandWindow {
public:
    void Create(HINSTANCE hinst);
    void Destroy();

    void ShowCandidates(const CandView& v, POINT caret);
    void ShowMenu(POINT pt, const std::vector<MenuItem>& items, size_t ctxIndex);
    void Hide();
    bool visible() const { return hwnd_ && IsWindowVisible(hwnd_); }
    // 菜单是否正在显示（此时鼠标捕获未释放）
    bool menu_open() const { return mode_ == kModeMenu; }
    size_t context_index() const { return ctx_; }

    // ---- 回调：全部在 UI 线程内同步调用 ----
    std::function<void(size_t)> onPick;                        // 左键选中某项
    std::function<void(size_t idx, POINT screen)> onContext;   // 右键点某项
    std::function<void(int cmd, size_t idx)> onCommand;        // 菜单命令
    std::function<void(int delta)> onPage;                     // 滚轮翻页

private:
    enum Mode { kModeCand, kModeMenu };

    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    void PaintCand(HDC hdc, const RECT& rc);
    void PaintMenu(HDC hdc, const RECT& rc);
    void LayoutCand();
    void LayoutMenu();
    int  HitRow(POINT clientPt) const;
    bool InWindow(POINT screenPt) const;
    void UpdateTracking();

    HWND hwnd_ = nullptr;
    Mode mode_ = kModeCand;

    CandView view_;
    std::vector<MenuItem> menu_;
    size_t ctx_ = 0;

    int dpi_ = 96;
    int fontH_ = 20;
    int rowH_ = 30;
    int headerH_ = 30;
    int width_ = 0;
    int height_ = 0;
    int hot_ = -1;
    int pressed_ = -1;
    POINT caret_{0, 0};
    bool tracking_ = false;
};

}  // namespace snow
