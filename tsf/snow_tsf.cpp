// 雪翼五笔 · 自研 TSF 文本服务（不依赖 Rime / Weasel / 任何第三方输入法）
//
// 组成：
//   1) CSnowTextService —— TSF 文本服务本体（ITfTextInputProcessor 等四个接口）
//   2) CSnowClassFactory —— COM 类厂
//   3) DllRegisterServer / DllUnregisterServer —— 自注册，安装脚本直接调用
//
// 键盘流程：a..y 进引擎组码 → 候选窗显示 → 空格/数字上屏，四码唯一自动上屏。
// v1.3 切换：左 Shift（单击松开）循环「五笔+拼音 → 拼音 → 五笔」；
//           Ctrl+空格切换中英文；其余 Ctrl/Alt/Win 组合一律直通。
// 标点：中文+全角时按标点键输出全角符号；组码时用 , . 或 - = 翻页，
//       其余标点键先上屏当前候选再输出符号（v1.3 修复「符号键打不出」）。
// 造词：组码中按 Tab 把首选并入造词缓冲，可继续输入多段，回车完成并写入用户词库。
// 组合键策略：Ctrl / Alt / Win 任一修饰键按下时整键直通给应用，绝不占用
// Ctrl+C / Ctrl+V / Ctrl+X / Ctrl+A / Ctrl+Z / Ctrl+S / Win+V / Alt+F4 等常用快捷键。

#define INITGUID
#include <windows.h>
#include <msctf.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

#include "snow_candwin.h"
#include "snow_config.h"
#include "snow_engine.h"
#include "snow_types.h"
#include "snow_version.h"

// mingw 的 msctf.h 没有导出这两个常量，这里自己补上
static const TfClientId kClientIdNull = 0;
static const DWORD kInvalidCookie = 0xFFFFFFFF;

// ------------------------------------------------------------------ 标识
// {6E1B2C7A-8F3D-4A55-9C21-5B7E0D4A9F01}
static const CLSID CLSID_SnowWubiTSF =
    {0x6e1b2c7a, 0x8f3d, 0x4a55, {0x9c, 0x21, 0x5b, 0x7e, 0x0d, 0x4a, 0x9f, 0x01}};
// {8B3E5D12-7C4A-4E96-A1F3-2D9C6B0E7A45}
static const GUID GUID_SnowWubiProfile =
    {0x8b3e5d12, 0x7c4a, 0x4e96, {0xa1, 0xf3, 0x2d, 0x9c, 0x6b, 0x0e, 0x7a, 0x45}};
// v1.3：把 Ctrl+空格登记为 TSF preserved key，确保系统切换输入法的热键
// 不会先于本服务把它吃掉；同时保留 OnKeyDown 里的直接拦截作双保险。
static const GUID GUID_SnowCtrlSpace =
    {0x9a7d2e31, 0x4c6b, 0x4f80, {0xb2, 0x11, 0x5e, 0x33, 0x8a, 0x7c, 0x92, 0x01}};

static const wchar_t* kServiceName = L"雪翼五笔";
static const wchar_t* kFeedbackMail = L"sinopartsghana@gmail.com";

HINSTANCE g_hinst = nullptr;
static LONG g_dllRefs = 0;

// ------------------------------------------------------------------ 工具
static std::wstring ModuleDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(g_hinst, path, MAX_PATH);
    std::wstring p(path);
    const size_t pos = p.find_last_of(L'\\');
    return pos == std::wstring::npos ? p : p.substr(0, pos);
}

static std::wstring AppDataDir() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
    std::wstring dir = (n && n < MAX_PATH) ? std::wstring(buf) : ModuleDir();
    dir += L"\\SnowWubi";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

// 调试日志：只有 %APPDATA%\SnowWubi\tsf.debug 存在时才写，
// 正式用户机器上不会产生任何日志文件。
// 每次调用都重新判定开关，不缓存——缓存会让"后来才建的开关"永远不生效，
// 排查时最容易被它骗。
static void Logf(const wchar_t* fmt, ...) {
    const std::wstring dir = AppDataDir();
    if (GetFileAttributesW((dir + L"\\tsf.debug").c_str()) == INVALID_FILE_ATTRIBUTES) return;

    wchar_t buf[512]{};
    va_list ap;
    va_start(ap, fmt);
    wvsprintfW(buf, fmt, ap);
    va_end(ap);

    const std::wstring path = dir + L"\\tsf.log";
    HANDLE f = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    int n = WideCharToMultiByte(CP_UTF8, 0, buf, -1, nullptr, 0, nullptr, nullptr);
    std::string u(n ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, buf, -1, u.data(), n, nullptr, nullptr);
    DWORD w = 0;
    WriteFile(f, u.data(), (DWORD)u.size(), &w, nullptr);
    CloseHandle(f);
}

static std::wstring UrlEncode(const std::wstring& s) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string u(n, '\0');
    if (n) WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), u.data(), n, nullptr, nullptr);
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(u.size() * 3);
    for (unsigned char c : u) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back((char)c);
        } else if (c == ' ') {
            out.push_back('+');
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return std::wstring(out.begin(), out.end());
}

static std::wstring OsVersionString() {
    std::wstring v = L"Windows";
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", 0,
                      KEY_READ, &k) == ERROR_SUCCESS) {
        wchar_t name[128]{};
        wchar_t build[64]{};
        DWORD sz = sizeof(name), type = 0;
        if (RegQueryValueExW(k, L"ProductName", nullptr, &type, (BYTE*)name, &sz) == ERROR_SUCCESS) {
            v = name;
        }
        sz = sizeof(build);
        if (RegQueryValueExW(k, L"CurrentBuildNumber", nullptr, &type, (BYTE*)build, &sz) ==
                ERROR_SUCCESS && build[0]) {
            v += L" build ";
            v += build;
        }
        RegCloseKey(k);
    }
    SYSTEM_INFO si{};
    GetNativeSystemInfo(&si);
    if (si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64) v += L" x64";
    else if (si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64) v += L" arm64";
    return v;
}

// ------------------------------------------------------------------ 配置状态
// v1.2：中英 / 全半角 / 输入模式 / 快捷键 / 各类开关统一由 common/snow_config.h
// 的 ConfigFile 承载，输入法、状态栏、测试台读同一份 %APPDATA%\SnowWubi\engine_state.json。
// 这里不再自己解析 JSON，避免两边字段漂移。

// 左 / 右 Shift 判定：TSF 派发的 wParam 统一是 VK_SHIFT，
// 只能靠 lParam 里的扫描码（左 0x2A / 右 0x36）或按键状态区分。
static int ShiftSideFromKey(WPARAM wp, LPARAM lp) {
    if (wp != VK_SHIFT) return 0;
    const unsigned scan = (unsigned)((lp >> 16) & 0xFF);
    if (scan == 0x36) return 1;
    if (scan == 0x2A) return 0;
    if (GetKeyState(VK_RSHIFT) & 0x8000) return 1;
    return 0;
}

// ------------------------------------------------------------------ 编辑会话
class CEditSession : public ITfEditSession {
public:
    CEditSession(std::function<HRESULT(TfEditCookie)> fn) : fn_(std::move(fn)) {}

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        if (riid == IID_IUnknown || riid == IID_ITfEditSession) {
            *ppv = static_cast<ITfEditSession*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&ref_));
    }
    STDMETHODIMP_(ULONG) Release() override {
        const LONG c = InterlockedDecrement(&ref_);
        if (c == 0) delete this;
        return static_cast<ULONG>(c);
    }
    STDMETHODIMP DoEditSession(TfEditCookie ec) override { return fn_(ec); }

private:
    LONG ref_ = 1;
    std::function<HRESULT(TfEditCookie)> fn_;
};

// ------------------------------------------------------------------ 文本服务
class CSnowTextService : public ITfTextInputProcessor,
                         public ITfThreadMgrEventSink,
                         public ITfKeyEventSink,
                         public ITfCompositionSink {
public:
    CSnowTextService() { InterlockedIncrement(&g_dllRefs); }
    ~CSnowTextService() { InterlockedDecrement(&g_dllRefs); }

    // ---- IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        if (riid == IID_IUnknown || riid == IID_ITfTextInputProcessor) {
            *ppv = static_cast<ITfTextInputProcessor*>(this);
        } else if (riid == IID_ITfThreadMgrEventSink) {
            *ppv = static_cast<ITfThreadMgrEventSink*>(this);
        } else if (riid == IID_ITfKeyEventSink) {
            *ppv = static_cast<ITfKeyEventSink*>(this);
        } else if (riid == IID_ITfCompositionSink) {
            *ppv = static_cast<ITfCompositionSink*>(this);
        } else {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&ref_));
    }
    STDMETHODIMP_(ULONG) Release() override {
        const LONG c = InterlockedDecrement(&ref_);
        if (c == 0) delete this;
        return static_cast<ULONG>(c);
    }

    // ---- ITfTextInputProcessor
    STDMETHODIMP Activate(ITfThreadMgr* ptim, TfClientId tid) override;
    STDMETHODIMP Deactivate() override;

    // ---- ITfThreadMgrEventSink
    STDMETHODIMP OnInitDocumentMgr(ITfDocumentMgr*) override { return S_OK; }
    STDMETHODIMP OnUninitDocumentMgr(ITfDocumentMgr*) override { return S_OK; }
    STDMETHODIMP OnSetFocus(ITfDocumentMgr* dimFocus, ITfDocumentMgr*) override;
    STDMETHODIMP OnPushContext(ITfContext*) override { return S_OK; }
    STDMETHODIMP OnPopContext(ITfContext*) override { return S_OK; }

    // ---- ITfKeyEventSink
    STDMETHODIMP OnSetFocus(BOOL) override { return S_OK; }
    STDMETHODIMP OnTestKeyDown(ITfContext*, WPARAM, LPARAM, BOOL* eaten) override;
    STDMETHODIMP OnTestKeyUp(ITfContext*, WPARAM wp, LPARAM, BOOL* eaten) override;
    STDMETHODIMP OnKeyDown(ITfContext* ctx, WPARAM wp, LPARAM, BOOL* eaten) override;
    STDMETHODIMP OnKeyUp(ITfContext*, WPARAM, LPARAM, BOOL* eaten) override;
    STDMETHODIMP OnPreservedKey(ITfContext*, REFGUID rguid, BOOL* eaten) override {
        *eaten = FALSE;
        if (memcmp(&rguid, &GUID_SnowCtrlSpace, sizeof(GUID)) == 0) {
            *eaten = TRUE;
            ToggleChinese();
        }
        return S_OK;
    }

    // ---- ITfCompositionSink
    STDMETHODIMP OnCompositionTerminated(TfEditCookie, ITfComposition*) override;

private:
    HRESULT RunEdit(ITfContext* ctx, bool write, std::function<HRESULT(TfEditCookie)> fn);
    HRESULT UpdateComposition(TfEditCookie ec, const std::wstring& text);
    HRESULT FinishComposition(TfEditCookie ec, const std::wstring& finalText);
    HRESULT WriteSelectionText(TfEditCookie ec, const std::wstring& text);

    void CommitCurrent();
    void CommitText(const std::wstring& text);
    void FinishPhraseNow();
    void CancelComposition();
    void RefreshCandidates();
    void SyncPreedit();
    void BuildMenu(size_t idx, POINT pt);
    void RunCommand(int cmd, size_t idx);
    void OpenFeedback(const std::wstring& reason);
    void OpenDictManager();
    void CheckUpdate();
    bool InitializeEngine();
    void SyncConfig();        // 读最新配置 + 热重载用户词库
    void CycleMode();         // v1.3：左 Shift 循环三种输入模式
    void ToggleChinese();     // v1.3：Ctrl+空格切换中英
    bool OutputPunct(unsigned vk, bool shift);  // v1.3：先上屏编码再输出符号
    bool ShiftHeld() const { return (GetKeyState(VK_SHIFT) & 0x8000) != 0; }
    static bool CtrlHeld() { return (GetKeyState(VK_CONTROL) & 0x8000) != 0; }
    // 带 Ctrl / Alt / Win 的组合键属于系统或应用的快捷键，必须整体放行：
    // 只把字母"不当编码"是不够的，一旦 eaten，应用根本收不到这个键。
    bool ChordHeld() const {
        return (GetKeyState(VK_CONTROL) & 0x8000) != 0 ||
               (GetKeyState(VK_MENU)    & 0x8000) != 0 ||   // Alt / AltGr
               (GetKeyState(VK_LWIN)    & 0x8000) != 0 ||
               (GetKeyState(VK_RWIN)    & 0x8000) != 0;
    }

    LONG ref_ = 1;
    ITfThreadMgr* tim_ = nullptr;
    TfClientId tid_ = kClientIdNull;
    DWORD threadSinkCookie_ = kInvalidCookie;
    ITfContext* ctx_ = nullptr;
    ITfComposition* comp_ = nullptr;
    ITfRange* range_ = nullptr;
    POINT caret_{0, 0};
    snow::CandWindow cand_;
    snow::Engine engine_;
    snow::ConfigFile cfg_;
    bool engineReady_ = false;

    bool shiftDown_ = false;
    bool shiftAlone_ = false;
    int  shiftSide_ = 0;      // 0=左 1=右，ShiftSideFromKey 判定
    bool ctrlSpacePreserved_ = false;
};

// ------------------------------------------------------------------ 初始化
bool CSnowTextService::InitializeEngine() {
    if (engineReady_) return true;
    std::wstring err;
    const std::wstring dir = ModuleDir();
    const std::wstring appdata = AppDataDir();

    const std::wstring candidates[] = {
        dir + L"\\snowwubi.lex",
        dir + L"\\assets\\snowwubi.lex",
        appdata + L"\\snowwubi.lex",
    };
    std::wstring lex;
    for (const auto& p : candidates) {
        if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) {
            lex = p;
            break;
        }
    }
    const std::wstring pyCandidates[] = {
        dir + L"\\snowpinyin.lex",
        appdata + L"\\snowpinyin.lex",
    };
    std::wstring pyLex;
    for (const auto& p : pyCandidates) {
        if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) {
            pyLex = p;
            break;
        }
    }

    engineReady_ = engine_.Init(lex, pyLex, appdata + L"\\user.dict.tsv", &err);
    if (engineReady_) {
        engine_.SetConfig(cfg_.Get());
        Logf(L"A engine py=%d mode=%d\n", (int)engine_.pinyinAvailable(),
             (int)engine_.config().mode);
    }
    return engineReady_;
}

void CSnowTextService::SyncConfig() {
    engine_.SetConfig(cfg_.Get());
    // 状态栏「词库管理」改了词，这里热重载，无需重启输入法
    engine_.user().RefreshIfChanged();
}

void CSnowTextService::CycleMode() {
    CancelComposition();          // 切模式前先收掉当前 preedit，避免光标错位
    cfg_.Modify([](snow::Config& c) { c.mode = snow::NextMode(c.mode); });
    SyncConfig();
    Logf(L"M mode=%d\n", (int)cfg_.Get().mode);
}

void CSnowTextService::ToggleChinese() {
    cfg_.Modify([](snow::Config& c) { c.chinese = !c.chinese; });
    if (!cfg_.Get().chinese) CancelComposition();
    Logf(L"CS chinese=%d\n", (int)cfg_.Get().chinese);
}

bool CSnowTextService::OutputPunct(unsigned vk, bool shift) {
    std::wstring punct;
    const snow::Config& st = cfg_.Get();
    const bool mapped = st.fullpunct
        ? snow::MapFullWidthPunct(vk, shift, &punct)
        : snow::MapHalfWidthPunct(vk, shift, &punct);
    if (!mapped) return false;
    // 若正在组码 / 造词，先把当前候选文字取出，连同符号一起落地。
    // 过去组码中除翻页键外的符号键既不吞也不处理，用户看到的就是「打不出」；
    // 只 CommitText(punct) 会把 preedit 覆盖掉，所以这里必须拼上候选文字。
    std::wstring selected;
    if (engine_.phraseActive()) {
        if (engine_.AddPhraseSegment(0)) {
            std::wstring pt, pc;
            bool saved = false;
            if (engine_.FinishPhrase(&pt, &pc, &saved)) selected = pt;
        }
    } else if (!engine_.code().empty()) {
        engine_.Select(0, &selected);
    }
    CommitText(selected + punct);
    return true;
}

STDMETHODIMP CSnowTextService::Activate(ITfThreadMgr* ptim, TfClientId tid) {
    tim_ = ptim;
    if (tim_) tim_->AddRef();
    tid_ = tid;

    Logf(L"A enter tim=%p tid=%u\n", (void*)ptim, (unsigned)tid);
    if (tim_) {
        ITfSource* source = nullptr;
        const HRESULT shr = tim_->QueryInterface(IID_ITfSource, (void**)&source);
        Logf(L"A src hr=%08lx\n", (unsigned long)shr);
        if (SUCCEEDED(shr) && source) {
            source->AdviseSink(IID_ITfThreadMgrEventSink,
                               static_cast<ITfThreadMgrEventSink*>(this), &threadSinkCookie_);
            source->Release();
        }
        ITfKeystrokeMgr* km = nullptr;
        const HRESULT kqr = tim_->QueryInterface(IID_ITfKeystrokeMgr, (void**)&km);
        Logf(L"A km hr=%08lx\n", (unsigned long)kqr);
        if (SUCCEEDED(kqr) && km) {
            const HRESULT khr =
                km->AdviseKeyEventSink(tid_, static_cast<ITfKeyEventSink*>(this), TRUE);
            Logf(L"A advise tid=%u hr=%08lx\n", (unsigned)tid_, (unsigned long)khr);
            TF_PRESERVEDKEY pk{};
            pk.uVKey = VK_SPACE;
            pk.uModifiers = TF_MOD_CONTROL;
            const HRESULT phr = km->PreserveKey(
                tid_, GUID_SnowCtrlSpace, &pk, L"雪翼五笔 中英切换", 12);
            ctrlSpacePreserved_ = SUCCEEDED(phr);
            Logf(L"A preserve ctrl+space hr=%08lx\n", (unsigned long)phr);
            km->Release();
        }
    }

    cand_.Create(g_hinst);
    cfg_.Init(AppDataDir());
    // 首次运行写一份完整默认配置（含模式 / 快捷键 / 各类开关），
    // 状态栏与设置中心立刻能读到，不必等用户先点一次开关。
    cfg_.Modify([](snow::Config&) {});

    // 候选窗事件全部回灌到本对象
    cand_.onPick = [this](size_t idx) {
        std::wstring text;
        if (engine_.Select(idx, &text)) CommitText(text);
    };
    cand_.onContext = [this](size_t idx, POINT pt) { BuildMenu(idx, pt); };
    cand_.onCommand = [this](int cmd, size_t idx) { RunCommand(cmd, idx); };
    cand_.onPage = [this](int delta) {
        if (engine_.TurnPage(delta)) RefreshCandidates();
    };

    InitializeEngine();
    Logf(L"A activate pid=%u ready=%d\n", (unsigned)GetCurrentProcessId(), (int)engineReady_);
    return S_OK;
}

STDMETHODIMP CSnowTextService::Deactivate() {
    Logf(L"A deactivate pid=%u\n", (unsigned)GetCurrentProcessId());
    CancelComposition();
    if (tim_) {
        ITfSource* source = nullptr;
        if (threadSinkCookie_ != kInvalidCookie &&
            SUCCEEDED(tim_->QueryInterface(IID_ITfSource, (void**)&source)) && source) {
            source->UnadviseSink(threadSinkCookie_);
            source->Release();
        }
        ITfKeystrokeMgr* km = nullptr;
        const HRESULT kqr = tim_->QueryInterface(IID_ITfKeystrokeMgr, (void**)&km);
        Logf(L"A km hr=%08lx\n", (unsigned long)kqr);
        if (SUCCEEDED(kqr) && km) {
            if (ctrlSpacePreserved_) {
                TF_PRESERVEDKEY pk{};
                pk.uVKey = VK_SPACE;
                pk.uModifiers = TF_MOD_CONTROL;
                km->UnpreserveKey(GUID_SnowCtrlSpace, &pk);
                ctrlSpacePreserved_ = false;
            }
            km->UnadviseKeyEventSink(tid_);
            km->Release();
        }
        tim_->Release();
        tim_ = nullptr;
    }
    cand_.Destroy();
    if (ctx_) { ctx_->Release(); ctx_ = nullptr; }
    tid_ = kClientIdNull;
    threadSinkCookie_ = kInvalidCookie;
    return S_OK;
}

STDMETHODIMP CSnowTextService::OnSetFocus(ITfDocumentMgr* dimFocus, ITfDocumentMgr*) {
    CancelComposition();
    if (ctx_) { ctx_->Release(); ctx_ = nullptr; }
    if (dimFocus) {
        ITfContext* ctx = nullptr;
        if (SUCCEEDED(dimFocus->GetTop(&ctx)) && ctx) ctx_ = ctx;
    }
    cfg_.Get();
    return S_OK;
}

// ------------------------------------------------------------------ 编辑
HRESULT CSnowTextService::RunEdit(ITfContext* ctx, bool write,
                                  std::function<HRESULT(TfEditCookie)> fn) {
    if (!ctx) return E_FAIL;
    CEditSession* es = new CEditSession(std::move(fn));
    HRESULT sessionHr = S_OK;
    const DWORD flags = TF_ES_SYNC | (write ? TF_ES_READWRITE : TF_ES_READ);
    HRESULT hr = ctx->RequestEditSession(tid_, es, flags, &sessionHr);
    es->Release();
    if (FAILED(hr)) return hr;
    return sessionHr;
}

HRESULT CSnowTextService::UpdateComposition(TfEditCookie ec, const std::wstring& text) {
    if (!ctx_) return E_FAIL;

    if (!comp_) {
        TF_SELECTION ts{};
        ULONG fetched = 0;
        if (FAILED(ctx_->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &ts, &fetched)) || !ts.range)
            return E_FAIL;
        ITfRange* sel = ts.range;
        ITfContextComposition* cc = nullptr;
        HRESULT hr = ctx_->QueryInterface(IID_ITfContextComposition, (void**)&cc);
        if (FAILED(hr) || !cc) {
            sel->Release();
            return E_FAIL;
        }
        hr = cc->StartComposition(ec, sel, static_cast<ITfCompositionSink*>(this), &comp_);
        cc->Release();
        if (FAILED(hr) || !comp_) {
            sel->Release();
            return E_FAIL;
        }
        range_ = sel;  // 转移所有权
    }

    if (!range_) return E_FAIL;
    HRESULT hr = range_->SetText(ec, 0, text.c_str(), (LONG)text.size());
    if (FAILED(hr)) return hr;

    // v1.3：每次刷新 preedit 后把插入点强制收回编码末尾。
    // TSF 在 SetText 后可能把 selection 留在替换区起点，用户看到的就是
    // 「词语输入到一半光标跳回词首」。这里显式折叠到末尾并保持非选中态。
    ITfRange* tailRange = nullptr;
    if (SUCCEEDED(range_->Clone(&tailRange)) && tailRange) {
        tailRange->Collapse(ec, TF_ANCHOR_END);
        TF_SELECTION sel{};
        sel.range = tailRange;
        sel.style.ase = TF_AE_NONE;
        sel.style.fInterimChar = FALSE;
        ctx_->SetSelection(ec, 1, &sel);
        tailRange->Release();
    }

    // 取光标屏幕位置，给候选窗定位
    ITfContextView* view = nullptr;
    if (SUCCEEDED(ctx_->GetActiveView(&view)) && view) {
        ITfRange* tail = nullptr;
        if (SUCCEEDED(range_->Clone(&tail)) && tail) {
            tail->Collapse(ec, TF_ANCHOR_END);
            RECT rc{};
            BOOL clipped = FALSE;
            if (SUCCEEDED(view->GetTextExt(ec, tail, &rc, &clipped))) {
                caret_.x = rc.left;
                caret_.y = rc.bottom;
            }
            tail->Release();
        }
        view->Release();
    }
    return S_OK;
}

HRESULT CSnowTextService::FinishComposition(TfEditCookie ec, const std::wstring& finalText) {
    if (range_ && !finalText.empty()) {
        range_->SetText(ec, 0, finalText.c_str(), (LONG)finalText.size());
    } else if (range_) {
        range_->SetText(ec, 0, L"", 0);
    }
    if (comp_) {
        comp_->EndComposition(ec);
        comp_->Release();
        comp_ = nullptr;
    }
    if (range_) { range_->Release(); range_ = nullptr; }
    return S_OK;
}

HRESULT CSnowTextService::WriteSelectionText(TfEditCookie ec, const std::wstring& text) {
    if (!ctx_) return E_FAIL;
    TF_SELECTION ts{};
    ULONG fetched = 0;
    if (FAILED(ctx_->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &ts, &fetched)) || !ts.range)
        return E_FAIL;
    ITfRange* sel = ts.range;
    const HRESULT hr = sel->SetText(ec, 0, text.c_str(), (LONG)text.size());
    sel->Release();
    return hr;
}

void CSnowTextService::CommitText(const std::wstring& text) {
    RunEdit(ctx_, true, [&](TfEditCookie ec) {
        if (comp_ || range_) return FinishComposition(ec, text);
        return WriteSelectionText(ec, text);
    });
    cand_.Hide();
    engine_.Reset();
}

void CSnowTextService::CommitCurrent() {
    std::wstring text;
    if (engine_.Select(0, &text)) CommitText(text);
    else { cand_.Hide(); engine_.Reset(); }
}

void CSnowTextService::FinishPhraseNow() {
    std::wstring text, code;
    bool saved = false;
    if (engine_.FinishPhrase(&text, &code, &saved)) {
        CommitText(text);
    } else {
        cand_.Hide();
        engine_.Reset();
    }
}

void CSnowTextService::CancelComposition() {
    engine_.CancelPhrase();
    if (comp_ || range_) {
        RunEdit(ctx_, true, [&](TfEditCookie ec) { return FinishComposition(ec, L""); });
    }
    cand_.Hide();
    engine_.Reset();
}

// ------------------------------------------------------------------ 候选窗
void CSnowTextService::SyncPreedit() {
    const std::wstring text = engine_.phraseText() + engine_.code();
    if (text.empty()) {
        RunEdit(ctx_, true, [&](TfEditCookie ec) { return FinishComposition(ec, L""); });
    } else {
        RunEdit(ctx_, true, [&](TfEditCookie ec) { return UpdateComposition(ec, text); });
    }
}

void CSnowTextService::RefreshCandidates() {
    snow::CandView v;
    const auto& list = engine_.candidates();
    const size_t begin = engine_.pageBegin();
    const size_t len = engine_.pageLen();
    v.items.reserve(len);
    for (size_t i = begin; i < begin + len && i < list.size(); ++i) {
        snow::CandEntry e;
        e.text = list[i].text;
        e.user = list[i].user;
        e.fixed = list[i].fixedRank >= 0;
        // v1.3 反向标注：拼音来源给五笔码，五笔来源给拼音。
        // 用户自造词在未命中反向表时也会由 EncodeWord 现场算出五笔码。
        const int mode = cfg_.Get().mode;
        const bool fromPinyin = list[i].source == snow::kSrcPinyin ||
            (mode == snow::kModePinyin && list[i].source != snow::kSrcUser);
        std::wstring code = fromPinyin ? engine_.WubiFor(e.text)
                                       : engine_.PinyinFor(e.text);
        if (code.empty() && !fromPinyin) code = engine_.WubiFor(e.text);
        if (!code.empty()) e.tag = (fromPinyin ? L"五笔 " : L"拼音 ") + code;
        v.items.push_back(std::move(e));
    }
    v.code = engine_.code();
    v.preedit = engine_.phraseText();
    v.pageIndex = engine_.page();
    v.pageCount = engine_.pageCount();

    if (engine_.phraseActive()) {
        wchar_t buf[96]{};
        wsprintfW(buf, L"造词 %d 字 · Tab 续段 · 回车完成 · Esc 取消",
                  (int)engine_.phraseText().size());
        v.hint = buf;
    } else if (engine_.autoPinyinActive()) {
        v.hint = L"五笔打不出 · 已自动转拼音";
    } else if (engine_.fourCodeMenuActive()) {
        v.hint = L"四码选单 · 数字选词 · 右键管理词条";
    }

    if (v.items.empty() && v.preedit.empty()) cand_.Hide();
    else cand_.ShowCandidates(v, caret_);
}

// ------------------------------------------------------------------ 菜单
void CSnowTextService::BuildMenu(size_t idx, POINT pt) {
    const auto& list = engine_.candidates();
    const size_t at = engine_.pageBegin() + idx;
    if (at >= list.size()) return;
    const snow::Candidate& c = list[at];

    std::vector<snow::MenuItem> m;
    m.push_back({snow::kCmdFix, c.fixedRank == 0 ? L"已锁定到首位" : L"置顶并锁定", c.fixedRank != 0});
    m.push_back({snow::kCmdUp, L"上移一位", at > 0});
    m.push_back({snow::kCmdDown, L"下移一位", at + 1 < list.size()});
    m.push_back({snow::kCmdDelete, L"删除这个词", c.user});
    m.push_back({snow::kCmdResetOrder, L"恢复默认顺序", true});
    m.push_back({0, L"", false, true});
    m.push_back({snow::kCmdDictManager, L"词库 / 新词管理…", true});
    m.push_back({0, L"", false, true});
    m.push_back({snow::kCmdPrevPage, L"上一页", engine_.page() > 0});
    m.push_back({snow::kCmdNextPage, L"下一页", engine_.page() + 1 < engine_.pageCount()});
    m.push_back({0, L"", false, true});
    m.push_back({snow::kCmdCheckUpdate, L"检查更新…", true});
    m.push_back({snow::kCmdFeedback, L"反馈与建议…", true});

    cand_.ShowMenu(pt, m, idx);
}

void CSnowTextService::RunCommand(int cmd, size_t idx) {
    const auto& list = engine_.candidates();
    const size_t at = engine_.pageBegin() + idx;

    switch (cmd) {
        case snow::kCmdFix:
            if (at < list.size()) engine_.FixCandidate(list[at].text, engine_.code());
            break;
        case snow::kCmdUp:
            if (at < list.size()) engine_.MoveCandidate(list[at].text, engine_.code(), -1);
            break;
        case snow::kCmdDown:
            if (at < list.size()) engine_.MoveCandidate(list[at].text, engine_.code(), 1);
            break;
        case snow::kCmdDelete:
            if (at < list.size()) engine_.RemoveCandidate(list[at]);
            break;
        case snow::kCmdResetOrder:
            engine_.ClearFix(L"", engine_.code());
            break;
        case snow::kCmdPrevPage:
            engine_.TurnPage(-1);
            break;
        case snow::kCmdNextPage:
            engine_.TurnPage(1);
            break;
        case snow::kCmdDictManager:
            OpenDictManager();
            return;
        case snow::kCmdCheckUpdate:
            CheckUpdate();
            return;
        case snow::kCmdFeedback:
            OpenFeedback(L"");
            return;
        default:
            return;
    }
    RefreshCandidates();
}

// ------------------------------------------------------------------ 反馈 / 更新
// 打开状态栏进程内的词库 / 新词管理窗口。状态栏是单实例，第二个进程
// 会用自定义消息通知已运行的实例弹窗（见 snowbar.cpp 的 WM_SHOW_DICT）。
void CSnowTextService::OpenDictManager() {
    const std::wstring dir = ModuleDir();
    const std::wstring bar = dir + L"\\SnowWubiBar.exe";
    if (GetFileAttributesW(bar.c_str()) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(nullptr,
            L"未找到状态栏程序 SnowWubiBar.exe。\n请重新安装雪翼五笔完整包。",
            L"雪翼五笔 · 词库管理", MB_OK | MB_ICONINFORMATION);
        return;
    }
    ShellExecuteW(nullptr, L"open", bar.c_str(), L"/dict", dir.c_str(), SW_SHOWNORMAL);
}

void CSnowTextService::OpenFeedback(const std::wstring& reason) {
    const std::wstring dir = AppDataDir();
    SYSTEMTIME st{};
    GetLocalTime(&st);

    std::wstring body;
    body += L"雪翼五笔 " + std::wstring(kVersion) + L" 问题反馈\r\n";
    body += L"--------------------------------\r\n";
    wchar_t line[512]{};
    wsprintfW(line, L"时间: %04d-%02d-%02d %02d:%02d\r\n", st.wYear, st.wMonth, st.wDay,
              st.wHour, st.wMinute);
    body += line;
    body += L"系统: " + OsVersionString() + L"\r\n";
    wsprintfW(line, L"词库: %u 码条 / %u 候选\r\n", (unsigned)engine_.lex().entry_count(),
              (unsigned)engine_.lex().cand_count());
    body += line;
    wsprintfW(line, L"用户词: %u 条 / 锁定 %u 组\r\n", (unsigned)engine_.user().size(),
              (unsigned)engine_.user().lock_count());
    body += line;
    body += L"--------------------------------\r\n";
    body += L"请在这里描述问题（哪个软件、什么操作、期望结果）：\r\n\r\n";
    if (!reason.empty()) body += reason + L"\r\n";

    // 同时落盘一份，方便用户手动附到邮件里
    const std::wstring file = dir + L"\\feedback_last.txt";
    HANDLE f = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        int n = WideCharToMultiByte(CP_UTF8, 0, body.c_str(), (int)body.size(),
                                    nullptr, 0, nullptr, nullptr);
        std::string u(n, '\0');
        WideCharToMultiByte(CP_UTF8, 0, body.c_str(), (int)body.size(), u.data(), n, nullptr, nullptr);
        DWORD written = 0;
        WriteFile(f, u.data(), (DWORD)u.size(), &written, nullptr);
        CloseHandle(f);
    }

    std::wstring url = L"mailto:";
    url += kFeedbackMail;
    url += L"?subject=" + UrlEncode(std::wstring(L"雪翼五笔反馈 v") + kVersion);
    url += L"&body=" + UrlEncode(body);
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void CSnowTextService::CheckUpdate() {
    // 更新源：程序目录 update.json，格式 {"version":"1.2.0","url":"https://...","notes":"..."}
    const std::wstring path = ModuleDir() + L"\\update.json";
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    std::wstring latest, url, notes;
    if (f != INVALID_HANDLE_VALUE) {
        char buf[4096]{};
        DWORD read = 0;
        ReadFile(f, buf, sizeof(buf) - 1, &read, nullptr);
        CloseHandle(f);
        auto pick = [&](const char* key) -> std::wstring {
            const char* p = strstr(buf, key);
            if (!p) return L"";
            p += strlen(key);
            while (*p && (*p == ' ' || *p == ':')) ++p;
            if (*p != '"') return L"";
            ++p;
            std::string v;
            while (*p && *p != '"') v.push_back(*p++);
            int n = MultiByteToWideChar(CP_UTF8, 0, v.c_str(), (int)v.size(), nullptr, 0);
            std::wstring w(n, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, v.c_str(), (int)v.size(), w.data(), n);
            return w;
        };
        latest = pick("\"version\"");
        url = pick("\"url\"");
        notes = pick("\"notes\"");
    }

    std::wstring msg;
    const std::wstring ver = kVersion;
    if (latest.empty()) {
        msg = L"当前版本：" + ver + L"\n\n未找到更新源 update.json。\n"
              L"如需自动检查更新，请把 update.json 放到安装目录。";
        MessageBoxW(nullptr, msg.c_str(), L"雪翼五笔 · 检查更新", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (latest == ver) {
        msg = L"当前版本：" + ver + L"\n已是最新版本。";
        MessageBoxW(nullptr, msg.c_str(), L"雪翼五笔 · 检查更新", MB_OK | MB_ICONINFORMATION);
        return;
    }
    msg = L"发现新版本：" + latest + L"\n当前版本：" + ver + L"\n\n";
    if (!notes.empty()) msg += notes + L"\n\n";
    msg += L"是否现在打开下载页面？";
    if (MessageBoxW(nullptr, msg.c_str(), L"雪翼五笔 · 检查更新",
                    MB_YESNO | MB_ICONQUESTION) == IDYES && !url.empty()) {
        ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

// ------------------------------------------------------------------ 键盘
STDMETHODIMP CSnowTextService::OnTestKeyDown(ITfContext*, WPARAM wp, LPARAM lp, BOOL* eaten) {
    *eaten = FALSE;
    Logf(L"T in wp=%u pid=%u ready=%d\n", (unsigned)wp, (unsigned)GetCurrentProcessId(),
         (int)engineReady_);
    if (!engineReady_) { return S_OK; }

    // v1.3：Ctrl+空格专门用来切换中英，必须先于通用「组合键直通」拦截
    if (wp == VK_SPACE && CtrlHeld()) { *eaten = TRUE; return S_OK; }

    // 组合键直通，必须在读状态 / 判断字母之前拦截：中文模式下 C/V/X/A/Z/S/F
    // 都是合法编码，若不拦就会把 Ctrl+C、Ctrl+V 的字母吃掉。
    if (ChordHeld()) {
        shiftAlone_ = false;
        Logf(L"T chord passthrough wp=%u\n", (unsigned)wp);
        return S_OK;
    }

    SyncConfig();
    const snow::Config& st = cfg_.Get();

    if (wp == VK_SHIFT) {                        // Shift 永远直通，用来切换中英
        shiftSide_ = ShiftSideFromKey(wp, lp);  // 区分左 / 右 Shift
        shiftAlone_ = true;
        return S_OK;
    }
    shiftAlone_ = false;                         // 按下其它键 → Shift 是组合键

    if (!st.chinese) {
        // 英文模式默认整键直通。仅当「全角字母数字」开启时吞下可映射字符，
        // 其余（含所有 Ctrl/Alt/Win 组合）一律放行，不占用任何常用快捷键。
        if (st.fullshape && ((wp >= 'A' && wp <= 'Z') ||
                             (wp >= '0' && wp <= '9') || wp == VK_SPACE)) {
            *eaten = TRUE;
        }
        return S_OK;
    }

    const bool hasCode = !engine_.code().empty();
    const bool phrase = engine_.phraseActive();

    if (wp >= 'A' && wp <= 'Z') {
        const wchar_t ch = (wchar_t)(wp - 'A' + 'a');
        // 五笔模式 a-y；拼音 / 混输模式 a-z（z 是合法拼音首字母）
        if (st.codeChar(ch) && !ShiftHeld() && engine_.code().size() < engine_.maxCodeLen)
            *eaten = TRUE;
        return S_OK;
    }

    if (hasCode) {
        switch (wp) {
            case VK_SPACE: case VK_ESCAPE: case VK_BACK: case VK_RETURN:
            case VK_OEM_PERIOD: case VK_OEM_COMMA: case VK_OEM_MINUS: case VK_OEM_PLUS:
            case VK_OEM_4: case VK_OEM_6:
                *eaten = TRUE;
                return S_OK;
            case VK_TAB:                       // 造词启动 / 续段；Shift+Tab 直通
                if (!ShiftHeld()) *eaten = TRUE;
                return S_OK;
            default:
                // v1.3：组码中的其它符号键也要吞下，否则 OnKeyDown 不会处理，
                // 用户按了没反应（「符号键打不出」）。
                if ((wp >= '1' && wp <= '9') || snow::IsPunctKey((unsigned)wp))
                    *eaten = TRUE;
                return S_OK;
        }
    }

    if (phrase) {
        if (wp == VK_RETURN || wp == VK_SPACE || wp == VK_BACK || wp == VK_ESCAPE)
            *eaten = TRUE;
    }

    // 全角 / 半角标点都由输入法显式输出，避免不同键盘布局的 OEM 键位差异
    if (snow::IsPunctKey((unsigned)wp)) *eaten = TRUE;
    return S_OK;
}

STDMETHODIMP CSnowTextService::OnKeyDown(ITfContext* ctx, WPARAM wp, LPARAM lp, BOOL* eaten) {
    *eaten = FALSE;
    if (!engineReady_ || !ctx) return S_OK;
    if (!ctx_) { ctx_ = ctx; ctx_->AddRef(); }

    // v1.3：Ctrl+空格 = 中英切换；其余组合键仍整体直通
    if (wp == VK_SPACE && CtrlHeld()) {
        *eaten = TRUE;
        ToggleChinese();
        return S_OK;
    }

    // 与 OnTestKeyDown 一致的双保险：带 Ctrl/Alt/Win 的组合键完全不处理。
    if (ChordHeld()) {
        shiftAlone_ = false;
        return S_OK;
    }

    SyncConfig();
    const snow::Config& st = cfg_.Get();

    if (wp == VK_SHIFT) {
        shiftSide_ = ShiftSideFromKey(wp, lp);
        shiftDown_ = true;
        shiftAlone_ = true;
        Logf(L"D shift down side=%d\n", shiftSide_);
        return S_OK;                              // 不吞，让应用照常处理
    }
    shiftAlone_ = false;
    if (wp == VK_RETURN || wp == VK_SPACE || wp == VK_BACK) {
        Logf(L"D wp=%u phrase=%d code=%u cands=%u\n", (unsigned)wp,
             (int)engine_.phraseActive(),
             (unsigned)engine_.code().size(), (unsigned)engine_.candidates().size());
    }

    if (!st.chinese) {
        // 英文模式：默认全部直通。开启「全角字母数字」后把 A-Z / 0-9 / 空格
        // 转成全角字符上屏；其余按键（含所有组合键）依然直通。
        if (st.fullshape) {
            const bool shift = ShiftHeld();
            wchar_t base = 0;
            if (wp >= 'A' && wp <= 'Z') base = (wchar_t)(shift ? wp : (wp - 'A' + 'a'));
            else if (wp >= '0' && wp <= '9') base = (wchar_t)wp;
            else if (wp == VK_SPACE) base = L' ';
            if (base) {
                std::wstring full;
                if (snow::MapFullShapeChar(base, &full)) {
                    *eaten = TRUE;
                    CommitText(full);
                }
            }
        }
        return S_OK;
    }

    const bool hasCode = !engine_.code().empty();
    const bool phrase = engine_.phraseActive();
    const bool shift = ShiftHeld();

    // ---- 字母组码
    if (wp >= 'A' && wp <= 'Z') {
        const wchar_t ch = (wchar_t)(wp - 'A' + 'a');
        if (st.codeChar(ch) && !shift && engine_.code().size() < engine_.maxCodeLen) {
            std::wstring commit;
            engine_.HandleChar(ch, &commit, !phrase);   // 造词中不自动上屏，留给用户确认
            *eaten = TRUE;
            if (!commit.empty()) {
                CommitText(commit);
            } else {
                SyncPreedit();
                RefreshCandidates();
            }
        }
        return S_OK;
    }

    // ---- 无编码：造词收尾 + 全角标点
    if (!hasCode) {
        if (phrase) {
            if (wp == VK_RETURN || wp == VK_SPACE || wp == VK_BACK) {
                *eaten = TRUE;
                FinishPhraseNow();                      // 退格也不丢字，直接把缓冲落地
                return S_OK;
            }
            if (wp == VK_ESCAPE) {
                *eaten = TRUE;
                CancelComposition();
                return S_OK;
            }
        }
        if (snow::IsPunctKey((unsigned)wp)) {
            std::wstring punct;
            const bool mapped = st.fullpunct
                ? snow::MapFullWidthPunct((unsigned)wp, shift, &punct)
                : snow::MapHalfWidthPunct((unsigned)wp, shift, &punct);
            if (mapped) {
                *eaten = TRUE;
                if (phrase) FinishPhraseNow();          // 先把造词文字落地，再补标点
                CommitText(punct);
            }
        }
        return S_OK;
    }

    // ---- 组码中
    // 造词：Tab 把当前首选并入造词缓冲，继续输入下一段。只在组码中接管，
    // 无编码时 Tab 完全直通给应用；不使用 Ctrl 组合，避免占用常用快捷键。
    if (wp == VK_TAB && !ShiftHeld()) {
        *eaten = TRUE;
        if (engine_.AddPhraseSegment(0)) {
            SyncPreedit();
            RefreshCandidates();
        }
        return S_OK;
    }

    if (wp == VK_SPACE) {
        *eaten = TRUE;
        if (phrase && engine_.AddPhraseSegment(0)) {   // 造词中空格＝并入当前首选，继续下一段
            SyncPreedit();
            RefreshCandidates();
        } else {
            CommitCurrent();
        }
        return S_OK;
    }

    if (wp == VK_RETURN) {
        *eaten = TRUE;
        // 造词分段只用空格（见上面 VK_SPACE 分支），回车一律完成上屏。
        // 原 Ctrl+回车 已废弃 —— 不能占用任何 Ctrl 组合快捷键。
        if (phrase) {
            engine_.AddPhraseSegment(0);               // 最后一段并入
            FinishPhraseNow();                         // 回车完成造词
            return S_OK;
        }
        CommitCurrent();                               // 普通回车：上屏首选
        return S_OK;
    }

    if (wp == VK_ESCAPE) {
        *eaten = TRUE;
        CancelComposition();
        return S_OK;
    }

    if (wp == VK_BACK) {
        *eaten = TRUE;
        if (engine_.Backspace()) {
            SyncPreedit();
            if (engine_.code().empty() && !engine_.phraseActive()) {
                cand_.Hide();
            } else {
                RefreshCandidates();
            }
        } else if (engine_.phraseActive()) {
            engine_.CancelPhrase();                // 缓冲退无可退 → 取消造词
            CancelComposition();
        }
        return S_OK;
    }

    if (wp >= '1' && wp <= '9') {
        *eaten = TRUE;
        if (phrase) {                                  // 造词中：数字＝选一段，继续造词
            if (engine_.AddPhraseSegment((size_t)(wp - '1'))) {
                SyncPreedit();
                RefreshCandidates();
            }
        } else {
            std::wstring text;
            if (engine_.Select((size_t)(wp - '1'), &text)) CommitText(text);
        }
        return S_OK;
    }

    // ---- 翻页：, . - = 与 [ ]
    switch (wp) {
        case VK_OEM_PERIOD: case VK_OEM_PLUS: case VK_OEM_6:
            *eaten = TRUE;
            if (engine_.TurnPage(1)) RefreshCandidates();
            return S_OK;
        case VK_OEM_COMMA: case VK_OEM_MINUS: case VK_OEM_4:
            *eaten = TRUE;
            if (engine_.TurnPage(-1)) RefreshCandidates();
            return S_OK;
        default:
            break;
    }
    if (snow::IsPunctKey((unsigned)wp)) {
        *eaten = TRUE;
        OutputPunct((unsigned)wp, shift);
    }
    return S_OK;
}

// TSF 对单纯的修饰键只会走 TestKeyUp（TestKeyDown 返回 FALSE 时不再派发 KeyUp），
// 所以中英切换必须挂在这里，而不是 OnKeyUp。
STDMETHODIMP CSnowTextService::OnTestKeyUp(ITfContext*, WPARAM wp, LPARAM, BOOL* eaten) {
    *eaten = FALSE;
    if (wp != VK_SHIFT) return S_OK;

    const bool alone = shiftAlone_;
    shiftAlone_ = false;
    shiftDown_ = false;
    Logf(L"TU shift alone=%d\n", (int)alone);
    if (!alone || !engineReady_) return S_OK;

    SyncConfig();
    const snow::Config& cur = cfg_.Get();
    const int side = shiftSide_;
    if (cur.shiftMode == snow::kShiftOff) return S_OK;
    if (cur.shiftMode == snow::kShiftLeft && side != 0) return S_OK;
    if (cur.shiftMode == snow::kShiftRight && side != 1) return S_OK;

    // v1.3：单击 Shift 改为循环切换输入模式（五笔+拼音 → 拼音 → 五笔），
    // 中英切换改由 Ctrl+空格承担。
    CycleMode();
    Logf(L"TU cycled mode=%d side=%d sm=%d\n",
         (int)cfg_.Get().mode, side, cur.shiftMode);
    return S_OK;
}

STDMETHODIMP CSnowTextService::OnKeyUp(ITfContext*, WPARAM wp, LPARAM, BOOL* eaten) {
    *eaten = FALSE;
    if (wp == VK_SHIFT) {              // 状态已在 OnTestKeyUp 处理，这里只兜底清理
        shiftDown_ = false;
        shiftAlone_ = false;
    }
    return S_OK;
}

STDMETHODIMP CSnowTextService::OnCompositionTerminated(TfEditCookie, ITfComposition*) {
    if (comp_) { comp_->Release(); comp_ = nullptr; }
    if (range_) { range_->Release(); range_ = nullptr; }
    cand_.Hide();
    engine_.Reset();
    return S_OK;
}

// ------------------------------------------------------------------ 类厂
class CSnowClassFactory : public IClassFactory {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        if (riid == IID_IUnknown || riid == IID_IClassFactory) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&ref_));
    }
    STDMETHODIMP_(ULONG) Release() override {
        const LONG c = InterlockedDecrement(&ref_);
        if (c == 0) delete this;
        return static_cast<ULONG>(c);
    }
    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override {
        if (ppv) *ppv = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        auto* svc = new (std::nothrow) CSnowTextService();
        if (!svc) return E_OUTOFMEMORY;
        const HRESULT hr = svc->QueryInterface(riid, ppv);
        svc->Release();
        return hr;
    }
    STDMETHODIMP LockServer(BOOL lock) override {
        if (lock) InterlockedIncrement(&g_dllRefs);
        else InterlockedDecrement(&g_dllRefs);
        return S_OK;
    }

private:
    LONG ref_ = 1;
};

// ------------------------------------------------------------------ 导出
STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv) {
    if (ppv) *ppv = nullptr;
    if (rclsid != CLSID_SnowWubiTSF) return CLASS_E_CLASSNOTAVAILABLE;
    auto* factory = new (std::nothrow) CSnowClassFactory();
    if (!factory) return E_OUTOFMEMORY;
    const HRESULT hr = factory->QueryInterface(riid, ppv);
    factory->Release();
    return hr;
}

STDAPI DllCanUnloadNow() { return g_dllRefs == 0 ? S_OK : S_FALSE; }

static bool SetRegString(HKEY root, const wchar_t* sub, const wchar_t* name, const wchar_t* value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, sub, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return false;
    const DWORD bytes = value ? (DWORD)((wcslen(value) + 1) * sizeof(wchar_t)) : 0;
    const LSTATUS st = RegSetValueExW(key, name, 0, REG_SZ, (const BYTE*)value, bytes);
    RegCloseKey(key);
    return st == ERROR_SUCCESS;
}

// ------------------------------------------------------------------ 语言列表
//
// 光把 TIP 写进 HKLM\SOFTWARE\Microsoft\CTF\TIP 还不够：Win10/11 的
// 「语言首选项 → 中文(简体) → 键盘」列表实际以
//   HKCU\Control Panel\International\User Profile\<lang-tag>
// 下的 "0804:{CLSID}{PROFILE}" = DWORD 排序号 为准。
// 只调 InstallLayoutOrTip / Set-WinUserLanguageList 时，系统会拿这张表做校验，
// 表里没有就直接把 TIP 过滤掉，而且返回值还是成功——很难查。
// 所以这里两步都做：先补表，再让 input.dll 刷新一次。
using FnInstallLayoutOrTip = BOOL(WINAPI*)(LPCWSTR, DWORD);
static const DWORD kIlotUninstall = 0x00000001;

static void RefreshLanguageList(const std::wstring& tipId, bool uninstall) {
    HMODULE input = LoadLibraryW(L"input.dll");
    if (!input) return;
    auto fn = (FnInstallLayoutOrTip)GetProcAddress(input, "InstallLayoutOrTip");
    if (fn) fn(tipId.c_str(), uninstall ? kIlotUninstall : 0);
    FreeLibrary(input);
}

// 找到（或创建）简体中文的语言标签键
static std::wstring ChineseUserProfileKey() {
    static const wchar_t* kRoot = L"Control Panel\\International\\User Profile";
    std::wstring found;
    HKEY root = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRoot, 0, KEY_READ, &root) == ERROR_SUCCESS) {
        wchar_t name[128]{};
        for (DWORD i = 0;; ++i) {
            DWORD len = 128;
            if (RegEnumKeyExW(root, i, name, &len, nullptr, nullptr, nullptr, nullptr) !=
                ERROR_SUCCESS) {
                break;
            }
            if (wcsncmp(name, L"zh-Hans", 7) == 0) {
                found = name;
                break;
            }
        }
        RegCloseKey(root);
    }
    if (found.empty()) found = L"zh-Hans-CN";
    return std::wstring(kRoot) + L"\\" + found;
}

static bool AddToUserLanguageList(const std::wstring& tipId) {
    const std::wstring key = ChineseUserProfileKey();
    HKEY h = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, nullptr, 0,
                        KEY_READ | KEY_WRITE, nullptr, &h, nullptr) != ERROR_SUCCESS) {
        return false;
    }

    // 已经有就只刷新一下顺序号
    DWORD order = 0, size = sizeof(order), type = 0;
    if (RegQueryValueExW(h, tipId.c_str(), nullptr, &type, (BYTE*)&order, &size) !=
            ERROR_SUCCESS || type != REG_DWORD) {
        // 排序号取现有最大值 +1，保证排在已安装输入法之后
        DWORD maxOrder = 0;
        wchar_t name[256]{};
        for (DWORD i = 0;; ++i) {
            DWORD len = 256, val = 0, sz = sizeof(val), ty = 0;
            if (RegEnumValueW(h, i, name, &len, nullptr, &ty, (BYTE*)&val, &sz) != ERROR_SUCCESS) {
                break;
            }
            if (ty == REG_DWORD && val > maxOrder) maxOrder = val;
        }
        order = maxOrder + 1;
        RegSetValueExW(h, tipId.c_str(), 0, REG_DWORD, (const BYTE*)&order, sizeof order);
    }
    RegCloseKey(h);
    return true;
}

static void RemoveFromUserLanguageList(const std::wstring& tipId) {
    const std::wstring key = ChineseUserProfileKey();
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_SET_VALUE, &h) == ERROR_SUCCESS) {
        RegDeleteValueW(h, tipId.c_str());
        RegCloseKey(h);
    }
}

// TSF 的分类（category）声明。没有这一步，输入法虽然在 CTF\TIP 里注册了、
// 也出现在语言列表里，但系统不认它是"键盘类输入法"——Win+Space 永远切不到它，
// ActivateProfile(GUID_TFCAT_TIP_KEYBOARD) 也找不到它。
// 这些键就是 ITfCategoryMgr::RegisterCategory 会写的东西，直接写更省事、
// 不依赖 DllRegisterServer 的调用方有没有初始化 COM。
//   键一：CTF\TIP\{clsid}\Category\Category\{cat}\{clsid}
//   键二：CTF\TIP\{clsid}\Category\Item\{clsid}\{cat}
struct TipCategory {
    const wchar_t* guid;
};
static const wchar_t* kTipCategories[] = {
    L"{34745C63-B2F0-4784-8B67-5E12C8701A31}",   // GUID_TFCAT_TIP_KEYBOARD
    L"{49D2F9CE-1F5E-11D7-A6D3-00065B84435C}",   // UIELEMENTENABLED
    L"{534C48C1-0607-4098-A521-4FC899C73E90}",   // IMMERSIVESUPPORT（UWP 应用里可用）
    L"{24AF3031-852D-40A2-BC09-8992898CE722}",   // SYSTRAYSUPPORT
};

static void SetTipCategory(const std::wstring& clsidKey, const std::wstring& clsid, bool add) {
    auto touch = [](const std::wstring& path, bool create) {
        HKEY k = nullptr;
        if (create) {
            // RegCreateKeyExW 的 phkResult 不能传 NULL（会直接返回参数错误）
            if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, nullptr, 0, KEY_WRITE,
                                nullptr, &k, nullptr) == ERROR_SUCCESS) {
                RegCloseKey(k);
            }
        } else {
            RegDeleteKeyW(HKEY_LOCAL_MACHINE, path.c_str());
        }
    };
    for (const wchar_t* cat : kTipCategories) {
        touch(clsidKey + L"\\Category\\Category\\" + cat + L"\\" + clsid, add);
        touch(clsidKey + L"\\Category\\Item\\" + clsid + L"\\" + cat, add);
    }
    if (!add) {
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, (clsidKey + L"\\Category\\Category").c_str());
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, (clsidKey + L"\\Category\\Item").c_str());
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, (clsidKey + L"\\Category").c_str());
    }
}

STDAPI DllRegisterServer() {
    wchar_t dllPath[MAX_PATH]{};
    GetModuleFileNameW(g_hinst, dllPath, MAX_PATH);

    wchar_t clsid[64]{};
    StringFromGUID2(CLSID_SnowWubiTSF, clsid, 64);
    wchar_t profile[64]{};
    StringFromGUID2(GUID_SnowWubiProfile, profile, 64);

    std::wstring clsidKey = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + clsid;
    SetRegString(HKEY_LOCAL_MACHINE, clsidKey.c_str(), nullptr, kServiceName);
    SetRegString(HKEY_LOCAL_MACHINE, (clsidKey + L"\\InprocServer32").c_str(), nullptr, dllPath);
    SetRegString(HKEY_LOCAL_MACHINE, (clsidKey + L"\\InprocServer32").c_str(),
                 L"ThreadingModel", L"Apartment");

    std::wstring tip = std::wstring(L"SOFTWARE\\Microsoft\\CTF\\TIP\\") + clsid;
    std::wstring lang = tip + L"\\LanguageProfile\\0x00000804\\" + profile;
    SetRegString(HKEY_LOCAL_MACHINE, tip.c_str(), L"DefaultDescription", kServiceName);
    SetRegString(HKEY_LOCAL_MACHINE, lang.c_str(), L"Description", kServiceName);
    SetRegString(HKEY_LOCAL_MACHINE, lang.c_str(), L"IconFile", dllPath);
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, lang.c_str(), 0, nullptr, 0,
                        KEY_WRITE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
        DWORD enable = 1, icon = 0;
        RegSetValueExW(key, L"Enable", 0, REG_DWORD, (const BYTE*)&enable, sizeof enable);
        RegSetValueExW(key, L"IconIndex", 0, REG_DWORD, (const BYTE*)&icon, sizeof icon);
        RegCloseKey(key);
    }

    // 0804:{CLSID}{PROFILE} —— 系统认的输入法标识
    const std::wstring tipId =
        std::wstring(L"0804:") + clsid + profile;
    SetTipCategory(tip.c_str(), clsid, true);
    AddToUserLanguageList(tipId);
    RefreshLanguageList(tipId, false);
    return S_OK;
}

STDAPI DllUnregisterServer() {
    wchar_t clsid[64]{};
    StringFromGUID2(CLSID_SnowWubiTSF, clsid, 64);
    wchar_t profile[64]{};
    StringFromGUID2(GUID_SnowWubiProfile, profile, 64);

    const std::wstring tipId = std::wstring(L"0804:") + clsid + profile;
    RemoveFromUserLanguageList(tipId);
    RefreshLanguageList(tipId, true);

    std::wstring clsidKey = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + clsid;
    std::wstring tip = std::wstring(L"SOFTWARE\\Microsoft\\CTF\\TIP\\") + clsid;
    std::wstring lang = tip + L"\\LanguageProfile\\0x00000804\\" + profile;
    SetTipCategory(tip.c_str(), clsid, false);
    // tip / clsidKey 下面还挂着 Category、LanguageProfile 等子键，
    // RegDeleteKeyW 只能删空键，逐个删完再删根很容易漏（实测卸载后 CTF TIP 键残留）。
    // 直接递归删树，保证卸载后注册表里不留幽灵输入法。
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, tip.c_str());
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, clsidKey.c_str());
    return S_OK;
}

BOOL APIENTRY DllMain(HMODULE hinst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_hinst = hinst;
        DisableThreadLibraryCalls(hinst);
    }
    return TRUE;
}
