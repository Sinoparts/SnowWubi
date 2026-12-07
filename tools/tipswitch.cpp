// 开发期小工具：把雪翼五笔切成当前会话的活动输入法。
//
// Win+Space 只在"语言"之间轮转，同一个语言下用哪个输入法是系统记着的
// "上次使用"，用它切换测试根本不可靠（会切到微软拼音身上，看起来像
// 我们的输入法坏了）。这里直接调 ITfInputProcessorProfileMgr。
//
// 用法：tipswitch.exe on | off | query
#include <windows.h>
#include <msctf.h>

#include <cstdio>

// mingw 的 msctf.h 没带这几个宏，按 SDK 里的取值补上
#ifndef TF_IPPMF_FORSESSION
#define TF_IPPMF_FORPROCESS 0x10000000
#define TF_IPPMF_FORSESSION 0x20000000
#define TF_IPPMF_FORTHREAD 0x40000000
#endif
#ifndef TF_PROFILETYPE_INPUTPROCESSOR
#define TF_PROFILETYPE_INPUTPROCESSOR 1
#endif

static const CLSID kClsid =
    {0x6E1B2C7A, 0x8F3D, 0x4A55, {0x9C, 0x21, 0x5B, 0x7E, 0x0D, 0x4A, 0x9F, 0x01}};
static const GUID kProfile =
    {0x8B3E5D12, 0x7C4A, 0x4E96, {0xA1, 0xF3, 0x2D, 0x9C, 0x6B, 0x0E, 0x7A, 0x45}};

static ITfInputProcessorProfileMgr* GetMgr() {
    ITfInputProcessorProfileMgr* mgr = nullptr;
    if (FAILED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
                                IID_ITfInputProcessorProfileMgr, (void**)&mgr))) {
        return nullptr;
    }
    return mgr;
}

int wmain(int argc, wchar_t** argv) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const wchar_t* cmd = argc > 1 ? argv[1] : L"on";

    // 必须有活动的 TSF 线程管理器，否则 ActivateProfile 只改注册表、
    // 不会真正把键盘交给目标输入法（返回值照样是 S_OK，很容易误判）。
    ITfThreadMgr* tm = nullptr;
    TfClientId tid = 0;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_ThreadMgr, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_ITfThreadMgr, (void**)&tm)) && tm) {
        tm->Activate(&tid);
    }

    ITfInputProcessorProfileMgr* mgr = GetMgr();
    if (!mgr) {
        wprintf(L"[x] 拿不到 ITfInputProcessorProfileMgr\n");
        return 1;
    }

    if (wcscmp(cmd, L"on") == 0) {
        HRESULT hr = mgr->ActivateProfile(TF_PROFILETYPE_INPUTPROCESSOR, 0x0804, kClsid,
                                          kProfile, nullptr, TF_IPPMF_FORSESSION);
        wprintf(L"ActivateProfile -> %08lx\n", hr);
    } else if (wcscmp(cmd, L"off") == 0) {
        HRESULT hr = mgr->DeactivateProfile(TF_PROFILETYPE_INPUTPROCESSOR, 0x0804, kClsid,
                                            kProfile, nullptr, TF_IPPMF_FORSESSION);
        wprintf(L"DeactivateProfile -> %08lx\n", hr);
    }

    TF_INPUTPROCESSORPROFILE cur{};
    if (SUCCEEDED(mgr->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD, &cur))) {
        wprintf(L"当前活动 clsid={%08lX-%04X-%04X} guid={%08lX-%04X-%04X}\n", cur.clsid.Data1,
                cur.clsid.Data2, cur.clsid.Data3, cur.guidProfile.Data1, cur.guidProfile.Data2,
                cur.guidProfile.Data3);
    }
    mgr->Release();
    if (tm) {
        tm->Deactivate();
        tm->Release();
    }
    CoUninitialize();
    return 0;
}
