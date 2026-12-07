// 雪翼五笔 · 图形化管理窗口实现
#include "snowdict.h"

#include <commdlg.h>

#include <algorithm>
#include <cstdlib>
#include <vector>

#include "snow_config.h"
#include "snow_lex.h"
#include "snow_user.h"

namespace {

const wchar_t* kDictClass = L"SnowWubiDictMgr";
const wchar_t* kHotkeyClass = L"SnowWubiHotkeyDlg";

enum : int {
    IDC_LIST = 1001, IDC_TEXT = 1002, IDC_CODE = 1003, IDC_WEIGHT = 1004,
    IDC_ADD = 1005, IDC_DEL = 1006, IDC_EDIT = 1007, IDC_FIX = 1008,
    IDC_UNFIX = 1009, IDC_IMPORT = 1010, IDC_EXPORT = 1011,
    IDC_CLEARFREQ = 1012, IDC_REFRESH = 1013, IDC_CLOSE = 1014,
    IDC_HK0 = 2000, IDC_HK_APPLY = 2010, IDC_HK_RESET = 2011,
    IDC_HK_CLOSE = 2012,
};

struct DictCtx {
    HINSTANCE hinst = nullptr;
    HWND dlg = nullptr, list = nullptr;
    HWND edText = nullptr, edCode = nullptr, edWeight = nullptr;
    snow::UserDict dict;
    snow::Lexicon lex;         // v1.3：新词留空编码时自动生成五笔码
    std::vector<snow::UserWord> items;
    std::wstring appdata;
};

struct HotkeyCtx {
    HINSTANCE hinst = nullptr;
    HWND dlg = nullptr;
    HWND combo[snow::kHkCount] = {};
    snow::ConfigFile* cfg = nullptr;
    std::function<void()> onChanged;
};

std::wstring GetText(HWND h) {
    if (!h) return L"";
    const int n = GetWindowTextLengthW(h);
    std::wstring s((size_t)n + 1, L'\0');
    GetWindowTextW(h, s.data(), n + 1);
    s.resize(n);
    return s;
}

HWND MakeCtl(HWND parent, const wchar_t* cls, const wchar_t* text,
             DWORD style, int x, int y, int w, int h, int id, HINSTANCE hinst,
             DWORD exStyle = 0) {
    return CreateWindowExW(exStyle, cls, text, WS_CHILD | WS_VISIBLE | style,
                           x, y, w, h, parent, (HMENU)(INT_PTR)id, hinst, nullptr);
}

void ApplyFontRec(HWND parent, HFONT f) {
    SendMessageW(parent, WM_SETFONT, (WPARAM)f, TRUE);
    EnumChildWindows(parent, [](HWND h, LPARAM p) -> BOOL {
        SendMessageW(h, WM_SETFONT, (WPARAM)p, TRUE);
        return TRUE;
    }, (LPARAM)f);
}

void CenterOnOwner(HWND dlg, HWND owner, int w, int h) {
    HMONITOR mon = MonitorFromWindow(owner ? owner : dlg, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    const int cx = (mi.rcWork.left + mi.rcWork.right) / 2;
    const int cy = (mi.rcWork.top + mi.rcWork.bottom) / 2;
    SetWindowPos(dlg, nullptr, cx - w / 2, cy - h / 2, w, h, SWP_NOZORDER);
}

// 自管模态循环：不用 PostQuitMessage，否则会把状态栏主窗口一起结束。
// WM_DESTROY 里发一条 WM_NULL 唤醒 GetMessage，循环靠 IsWindow(dlg) 退出。
void ModalLoop(HWND dlg, HWND owner) {
    if (owner && IsWindow(owner)) EnableWindow(owner, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetForegroundWindow(dlg);
    MSG msg{};
    while (IsWindow(dlg)) {
        const BOOL r = GetMessageW(&msg, nullptr, 0, 0);
        if (r <= 0) break;
        if (IsDialogMessageW(dlg, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (owner && IsWindow(owner)) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }
}

void WakeModal() {
    PostThreadMessageW(GetCurrentThreadId(), WM_NULL, 0, 0);
}

void RefreshList(DictCtx* c) {
    c->dict.RefreshIfChanged();
    c->items.clear();
    c->dict.ListAll(&c->items);
    SendMessageW(c->list, LB_RESETCONTENT, 0, 0);
    for (const auto& w : c->items) {
        const std::wstring line = w.text + L"\t" + w.code + L"\t" +
                                  std::to_wstring(w.weight);
        SendMessageW(c->list, LB_ADDSTRING, 0, (LPARAM)line.c_str());
    }
    int tabs[] = {130, 280};
    SendMessageW(c->list, LB_SETTABSTOPS, 2, (LPARAM)tabs);
    wchar_t buf[128];
    wsprintfW(buf, L"共 %u 个自造词 / %u 条词频记录（双击一行可载入编辑框）",
              (unsigned)c->items.size(), (unsigned)c->dict.freq_count());
    SetWindowTextW(GetDlgItem(c->dlg, 1099), buf);
}

int SelectedIndex(DictCtx* c) {
    const LRESULT r = SendMessageW(c->list, LB_GETCURSEL, 0, 0);
    return (r == LB_ERR) ? -1 : (int)r;
}

void LoadSelectionToEdits(DictCtx* c) {
    const int i = SelectedIndex(c);
    if (i < 0 || i >= (int)c->items.size()) return;
    SetWindowTextW(c->edText, c->items[i].text.c_str());
    SetWindowTextW(c->edCode, c->items[i].code.c_str());
    SetWindowTextW(c->edWeight, std::to_wstring(c->items[i].weight).c_str());
}

LRESULT CALLBACK DictProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    DictCtx* c = reinterpret_cast<DictCtx*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        c = static_cast<DictCtx*>(cs->lpCreateParams);
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)c);
        return DefWindowProcW(h, msg, wp, lp);
    }
    if (!c) return DefWindowProcW(h, msg, wp, lp);

    switch (msg) {
        case WM_COMMAND: {
            const int id = LOWORD(wp);
            const int code = HIWORD(wp);
            if (code == LBN_DBLCLK && id == IDC_LIST) { LoadSelectionToEdits(c); return 0; }
            if (code == LBN_SELCHANGE && id == IDC_LIST) { LoadSelectionToEdits(c); return 0; }
            if (code != BN_CLICKED && id < IDC_ADD) break;

            const std::wstring text = GetText(c->edText);
            std::wstring codeStr = GetText(c->edCode);
            const int weight = _wtoi(GetText(c->edWeight).c_str());
            const int sel = SelectedIndex(c);

            if (id == IDC_ADD) {
                if (text.empty()) {
                    MessageBoxW(h, L"请先填写词语。编码可以留空，系统会自动生成五笔码。",
                                L"新增词条", MB_OK | MB_ICONINFORMATION);
                    return 0;
                }
                if (codeStr.empty()) {
                    codeStr = c->lex.EncodeWord(text);
                    if (codeStr.empty()) {
                        MessageBoxW(h, L"无法自动编码：词中含有五笔词库没有的单字。\n请手动填写编码。",
                                    L"新增词条", MB_OK | MB_ICONWARNING);
                        return 0;
                    }
                    SetWindowTextW(c->edCode, codeStr.c_str());
                }
                const int w = weight > 0 ? weight : 60000;   // 新词默认高频置顶
                c->dict.Upsert(text, codeStr, w);
                c->dict.Bump(text, codeStr, 200);            // 写满词频，重启后仍在首位
                RefreshList(c);
            } else if (id == IDC_DEL) {
                if (sel < 0) { MessageBoxW(h, L"请先在列表里选中一行。", L"删除", MB_OK); return 0; }
                c->dict.Remove(c->items[sel].text, c->items[sel].code);
                RefreshList(c);
            } else if (id == IDC_EDIT) {
                if (sel < 0 || text.empty() || codeStr.empty()) {
                    MessageBoxW(h, L"请选中一行，并填写新的词 / 编码。", L"编辑", MB_OK); return 0;
                }
                c->dict.Remove(c->items[sel].text, c->items[sel].code);
                c->dict.Upsert(text, codeStr, weight > 0 ? weight : 12000);
                RefreshList(c);
            } else if (id == IDC_FIX) {
                if (sel < 0) return 0;
                std::vector<std::wstring> order{c->items[sel].text};
                c->dict.SetLockList(c->items[sel].code, order);
                MessageBoxW(h, L"已把该词固定为该编码下的首选。", L"置顶锁定", MB_OK);
                RefreshList(c);
            } else if (id == IDC_UNFIX) {
                if (sel < 0) return 0;
                c->dict.ClearLock(c->items[sel].code);
                RefreshList(c);
            } else if (id == IDC_IMPORT) {
                wchar_t file[MAX_PATH]{};
                OPENFILENAMEW ofn{};
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner = h;
                ofn.lpstrFilter = L"词库 TSV (*.tsv)\0*.tsv\0所有文件 (*.*)\0*.*\0";
                ofn.lpstrFile = file;
                ofn.nMaxFile = MAX_PATH;
                ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
                ofn.lpstrTitle = L"导入词库（每行：词<TAB>编码<TAB>权重）";
                if (GetOpenFileNameW(&ofn)) {
                    size_t added = 0;
                    if (c->dict.ImportFile(file, &added)) {
                        RefreshList(c);
                        MessageBoxW(h, (L"导入完成，合并 " + std::to_wstring(added) + L" 行。").c_str(),
                                    L"导入词库", MB_OK | MB_ICONINFORMATION);
                    } else {
                        MessageBoxW(h, L"导入失败：文件无法读取或格式不对。", L"导入词库",
                                    MB_OK | MB_ICONWARNING);
                    }
                }
            } else if (id == IDC_EXPORT) {
                wchar_t file[MAX_PATH]{};
                OPENFILENAMEW ofn{};
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner = h;
                ofn.lpstrFilter = L"词库 TSV (*.tsv)\0*.tsv\0";
                ofn.lpstrFile = file;
                ofn.nMaxFile = MAX_PATH;
                ofn.Flags = OFN_OVERWRITEPROMPT;
                ofn.lpstrDefExt = L"tsv";
                ofn.lpstrTitle = L"导出用户词库";
                if (GetSaveFileNameW(&ofn)) {
                    if (c->dict.ExportFile(file))
                        MessageBoxW(h, L"导出完成。", L"导出词库", MB_OK | MB_ICONINFORMATION);
                    else
                        MessageBoxW(h, L"导出失败：无法写入目标文件。", L"导出词库",
                                    MB_OK | MB_ICONWARNING);
                }
            } else if (id == IDC_CLEARFREQ) {
                c->dict.ClearFreq();
                RefreshList(c);
                MessageBoxW(h, L"已清空自动调频记录，候选顺序回到词库默认权重。",
                            L"高频词升格", MB_OK | MB_ICONINFORMATION);
            } else if (id == IDC_REFRESH) {
                RefreshList(c);
            } else if (id == IDC_CLOSE) {
                DestroyWindow(h);
            }
            return 0;
        }
        case WM_CLOSE:
            DestroyWindow(h);
            return 0;
        case WM_DESTROY:
            WakeModal();
            return 0;
        default:
            break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

LRESULT CALLBACK HotkeyProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    HotkeyCtx* c = reinterpret_cast<HotkeyCtx*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        c = static_cast<HotkeyCtx*>(cs->lpCreateParams);
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)c);
        return DefWindowProcW(h, msg, wp, lp);
    }
    if (!c) return DefWindowProcW(h, msg, wp, lp);

    switch (msg) {
        case WM_COMMAND: {
            const int id = LOWORD(wp);
            if (id == IDC_HK_APPLY || id == IDC_HK_RESET) {
                const bool reset = (id == IDC_HK_RESET);
                c->cfg->Modify([&](snow::Config& cfg) {
                    for (int i = 0; i < snow::kHkCount; ++i) {
                        if (reset) cfg.hotkeys[i] = 0;
                        else {
                            const LRESULT r = SendMessageW(c->combo[i], CB_GETCURSEL, 0, 0);
                            cfg.hotkeys[i] = (r == CB_ERR) ? 0 : (int)r;
                        }
                    }
                });
                if (c->onChanged) c->onChanged();
                if (reset) {
                    for (int i = 0; i < snow::kHkCount; ++i)
                        SendMessageW(c->combo[i], CB_SETCURSEL, 0, 0);
                    MessageBoxW(h, L"已恢复默认：所有自定义快捷键均关闭。\n"
                                   L"不会占用 Ctrl+C / Ctrl+V 等任何常用组合。",
                                L"快捷键设置", MB_OK | MB_ICONINFORMATION);
                } else {
                    DestroyWindow(h);
                }
                return 0;
            }
            if (id == IDC_HK_CLOSE) { DestroyWindow(h); return 0; }
            return 0;
        }
        case WM_CLOSE:
            DestroyWindow(h);
            return 0;
        case WM_DESTROY:
            WakeModal();
            return 0;
        default:
            break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void EnsureClasses(HINSTANCE hinst) {
    static bool dictDone = false, hkDone = false;
    if (!dictDone) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = DictProc;
        wc.hInstance = hinst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = kDictClass;
        RegisterClassExW(&wc);
        dictDone = true;
    }
    if (!hkDone) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = HotkeyProc;
        wc.hInstance = hinst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = kHotkeyClass;
        RegisterClassExW(&wc);
        hkDone = true;
    }
}

}  // namespace

void ShowDictManager(HINSTANCE hinst, HWND owner,
                     const std::wstring& appdataDir, bool focusNew) {
    EnsureClasses(hinst);
    DictCtx c;
    c.hinst = hinst;
    c.appdata = appdataDir;
    c.dict.Load(appdataDir + L"\\user.dict.tsv");

    // v1.3：加载五笔词库用于新词自动编码；词库缺失时只影响自动生成，
    // 其它管理功能照常可用。
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(hinst, exe, MAX_PATH);
    std::wstring dir(exe);
    const size_t slash = dir.find_last_of(L'\\');
    if (slash != std::wstring::npos) dir.resize(slash);
    const std::wstring lexPaths[] = {
        dir + L"\\snowwubi.lex",
        dir + L"\\assets\\snowwubi.lex",
        appdataDir + L"\\snowwubi.lex",
    };
    std::wstring lexErr;
    for (const auto& lp : lexPaths) {
        if (c.lex.Load(lp, &lexErr)) break;
    }

    c.dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, kDictClass,
        L"雪翼五笔 · 词库 / 新词管理", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, 660, 500,
        owner, nullptr, hinst, &c);
    if (!c.dlg) return;
    CenterOnOwner(c.dlg, owner, 660, 500);

    HFONT f = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    MakeCtl(c.dlg, L"STATIC", L"用户词库（词 / 编码 / 权重）", SS_LEFT,
            12, 10, 300, 20, 1098, hinst);
    c.list = MakeCtl(c.dlg, L"LISTBOX", L"",
        LBS_NOTIFY | LBS_USETABSTOPS | WS_VSCROLL | WS_HSCROLL | WS_TABSTOP,
        12, 32, 620, 220, IDC_LIST, hinst, WS_EX_CLIENTEDGE);
    MakeCtl(c.dlg, L"STATIC", L"", SS_LEFT, 12, 258, 620, 20, 1099, hinst);

    MakeCtl(c.dlg, L"STATIC", L"词", SS_LEFT, 12, 288, 30, 20, 1090, hinst);
    c.edText = MakeCtl(c.dlg, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP,
                       42, 286, 170, 24, IDC_TEXT, hinst, WS_EX_CLIENTEDGE);
    MakeCtl(c.dlg, L"STATIC", L"编码", SS_LEFT, 222, 288, 40, 20, 1091, hinst);
    c.edCode = MakeCtl(c.dlg, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP,
                       264, 286, 170, 24, IDC_CODE, hinst, WS_EX_CLIENTEDGE);
    MakeCtl(c.dlg, L"STATIC", L"权重", SS_LEFT, 444, 288, 40, 20, 1092, hinst);
    c.edWeight = MakeCtl(c.dlg, L"EDIT", L"12000", ES_NUMBER | WS_TABSTOP,
                         486, 286, 146, 24, IDC_WEIGHT, hinst, WS_EX_CLIENTEDGE);

    auto btn = [&](const wchar_t* t, int x, int id, int w = 96) {
        return MakeCtl(c.dlg, L"BUTTON", t, BS_PUSHBUTTON | WS_TABSTOP,
                       x, 320, w, 28, id, hinst);
    };
    btn(L"新增词条", 12, IDC_ADD);
    btn(L"删除选中", 116, IDC_DEL);
    btn(L"保存修改", 220, IDC_EDIT);
    btn(L"置顶锁定", 324, IDC_FIX, 104);
    btn(L"取消锁定", 436, IDC_UNFIX, 104);
    btn(L"刷新", 548, IDC_REFRESH, 84);

    auto btn2 = [&](const wchar_t* t, int x, int id, int w = 96) {
        return MakeCtl(c.dlg, L"BUTTON", t, BS_PUSHBUTTON | WS_TABSTOP,
                       x, 358, w, 28, id, hinst);
    };
    btn2(L"导入词库…", 12, IDC_IMPORT);
    btn2(L"导出词库…", 116, IDC_EXPORT);
    btn2(L"清空调频", 220, IDC_CLEARFREQ, 104);
    btn2(L"关闭", 548, IDC_CLOSE, 84);

    MakeCtl(c.dlg, L"STATIC",
        L"提示：编码留空会自动生成五笔码；新词默认高频置顶。拼音模式可手动填全拼（如 zhongguo）。改动即时生效。",
        SS_LEFT, 12, 400, 620, 40, 1093, hinst);

    ApplyFontRec(c.dlg, f);
    RefreshList(&c);
    if (focusNew) SetFocus(c.edText);
    ModalLoop(c.dlg, owner);
}

void ShowHotkeyDialog(HINSTANCE hinst, HWND owner, snow::ConfigFile* cfg,
                      const std::function<void()>& onChanged) {
    EnsureClasses(hinst);
    HotkeyCtx c;
    c.hinst = hinst;
    c.cfg = cfg;
    c.onChanged = onChanged;

    c.dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, kHotkeyClass,
        L"雪翼五笔 · 快捷键设置", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, 470, 320,
        owner, nullptr, hinst, &c);
    if (!c.dlg) return;
    CenterOnOwner(c.dlg, owner, 470, 320);

    static const wchar_t* kActions[snow::kHkCount] = {
        L"切换输入模式", L"打开词库管理", L"切换全角 / 半角", L"切换中 / 英",
    };
    const snow::Config& cur = cfg->Get();
    HFONT f = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    for (int i = 0; i < snow::kHkCount; ++i) {
        const int y = 20 + i * 44;
        MakeCtl(c.dlg, L"STATIC", kActions[i], SS_LEFT, 16, y + 4, 150, 22,
                3000 + i, hinst);
        c.combo[i] = MakeCtl(c.dlg, L"COMBOBOX", L"",
            CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
            172, y, 270, 200, IDC_HK0 + i, hinst);
        for (int k = 0; k < snow::kHotkeyPresetCount; ++k) {
            SendMessageW(c.combo[i], CB_ADDSTRING, 0,
                         (LPARAM)snow::kHotkeyPresets[k].name);
        }
        SendMessageW(c.combo[i], CB_SETCURSEL, cur.hotkeys[i], 0);
    }
    MakeCtl(c.dlg, L"STATIC",
        L"默认全部关闭，绝不占用 Ctrl+C / Ctrl+V 等常用组合。\n"
        L"若组合已被其它程序占用，状态栏会明确提示，不会静默生效。",
        SS_LEFT, 16, 202, 430, 44, 3009, hinst);
    MakeCtl(c.dlg, L"BUTTON", L"应用", BS_PUSHBUTTON | WS_TABSTOP,
            200, 254, 76, 28, IDC_HK_APPLY, hinst);
    MakeCtl(c.dlg, L"BUTTON", L"恢复默认", BS_PUSHBUTTON | WS_TABSTOP,
            284, 254, 90, 28, IDC_HK_RESET, hinst);
    MakeCtl(c.dlg, L"BUTTON", L"关闭", BS_PUSHBUTTON | WS_TABSTOP,
            382, 254, 70, 28, IDC_HK_CLOSE, hinst);

    ApplyFontRec(c.dlg, f);
    ModalLoop(c.dlg, owner);
}
