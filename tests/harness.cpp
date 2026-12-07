// 雪翼五笔 · 测试台
//
// 一个极简的 Win32 窗口 + 多行 EDIT 控件，专门给自动化验收用：
// 探针把键打进来，再用 WM_GETTEXT 把 EDIT 里的文字读回去断言。
// 比截图比对可靠得多，也不会被别的置顶窗口抢走输入。
//
// 关键点：启动时自己把这个线程的输入法切到雪翼五笔。
// 不这么做的话，验收脚本只能靠 Win+Space——而 Win+Space 只在"语言"之间
// 轮转，同一语言下用哪个输入法是系统记的"上次使用"，脚本很可能测的
// 其实是微软拼音，看起来就像我们的输入法坏了。
//
// 用法：harness.exe [--no-tip]
#include <windows.h>
#include <msctf.h>

#ifndef TF_IPPMF_FORTHREAD
#define TF_IPPMF_FORTHREAD 0x40000000
#define TF_IPPMF_DONTCARECURRENTINPUTLANGUAGE 0x00000004
#endif
#ifndef TF_PROFILETYPE_INPUTPROCESSOR
#define TF_PROFILETYPE_INPUTPROCESSOR 1
#endif

static HWND g_edit = nullptr;
static ITfThreadMgr* g_tm = nullptr;
static TfClientId g_tid = 0;

static const CLSID kClsid =
    {0x6E1B2C7A, 0x8F3D, 0x4A55, {0x9C, 0x21, 0x5B, 0x7E, 0x0D, 0x4A, 0x9F, 0x01}};
static const GUID kProfile =
    {0x8B3E5D12, 0x7C4A, 0x4E96, {0xA1, 0xF3, 0x2D, 0x9C, 0x6B, 0x0E, 0x7A, 0x45}};

// 把本线程的输入法切成指定 TIP。必须在窗口建好、线程有 TSF 管理器之后调用。
static void UseOurTip() {
    if (FAILED(CoCreateInstance(CLSID_TF_ThreadMgr, nullptr, CLSCTX_INPROC_SERVER,
                                IID_ITfThreadMgr, (void**)&g_tm)) ||
        !g_tm) {
        return;
    }
    if (FAILED(g_tm->Activate(&g_tid))) return;

    ITfInputProcessorProfileMgr* mgr = nullptr;
    if (FAILED(g_tm->QueryInterface(IID_ITfInputProcessorProfileMgr, (void**)&mgr)) || !mgr) {
        return;
    }
    mgr->ActivateProfile(TF_PROFILETYPE_INPUTPROCESSOR, 0x0804, kClsid, kProfile, nullptr,
                         TF_IPPMF_FORTHREAD | TF_IPPMF_DONTCARECURRENTINPUTLANGUAGE);
    mgr->Release();
}

static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            g_edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                     WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE |
                                         ES_AUTOVSCROLL | ES_NOHIDESEL,
                                     8, 8, 100, 100, h, (HMENU)1,
                                     GetModuleHandleW(nullptr), nullptr);
            HFONT f = CreateFontW(-24, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                                  OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                                  L"Microsoft YaHei UI");
            SendMessageW(g_edit, WM_SETFONT, (WPARAM)f, TRUE);
            SetFocus(g_edit);
            return 0;
        }
        case WM_SIZE: {
            if (g_edit) {
                MoveWindow(g_edit, 8, 8, LOWORD(lp) - 16, HIWORD(lp) - 16, TRUE);
            }
            return 0;
        }
        case WM_SETFOCUS:
            if (g_edit) SetFocus(g_edit);
            return 0;
        case WM_APP + 1:                       // 探针发来的"现在切输入法"
            UseOurTip();
            if (g_edit) SetFocus(g_edit);
            return 0;
        case WM_CLOSE:
            DestroyWindow(h);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hinst, HINSTANCE, PWSTR cmd, int) {
    const bool useTip = !(cmd && wcsstr(cmd, L"--no-tip"));

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(nullptr, IDC_IBEAM);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"SnowWubiHarness";
    RegisterClassExW(&wc);

    HWND h = CreateWindowExW(WS_EX_TOPMOST, L"SnowWubiHarness", L"雪翼测试台",
                             WS_OVERLAPPEDWINDOW, 80, 80, 960, 600,
                             nullptr, nullptr, hinst, nullptr);
    ShowWindow(h, SW_SHOW);
    UpdateWindow(h);
    SetForegroundWindow(h);

    if (useTip) {
        UseOurTip();
        // 切完把焦点交回编辑框，输入法的上下文要跟着焦点走
        if (g_edit) {
            SetFocus(g_edit);
            SendMessageW(h, WM_SETFOCUS, 0, 0);
        }
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_tm) {
        g_tm->Deactivate();
        g_tm->Release();
    }
    CoUninitialize();
    return 0;
}
