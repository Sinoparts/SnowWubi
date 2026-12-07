// 开发期小工具：列出系统里所有已安装的输入法（TSF profile），
// 并显示当前会话的活动输入法。排查"为什么 Win+Space 切不过去"用。
//
// 用法：tiplist.exe
#include <windows.h>
#include <msctf.h>

#include <cstdio>
#include <string>

static std::wstring GuidStr(REFGUID g) {
    wchar_t buf[64]{};
    StringFromGUID2(g, buf, 64);
    return buf;
}

int wmain() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    ITfInputProcessorProfiles* profiles = nullptr;
    if (FAILED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
                                IID_ITfInputProcessorProfiles, (void**)&profiles)) ||
        !profiles) {
        wprintf(L"CoCreateInstance 失败\n");
        return 1;
    }

    IEnumTfInputProcessorProfiles* en = nullptr;
    HRESULT hr = E_FAIL;
    ITfInputProcessorProfileMgr* mgr = nullptr;
    if (SUCCEEDED(profiles->QueryInterface(IID_ITfInputProcessorProfileMgr, (void**)&mgr)) && mgr) {
        TF_INPUTPROCESSORPROFILE filter{};
        // 不设 TF_IPP_CAPS_* 过滤，拿全部
        hr = mgr->EnumProfiles(0, &en);
    }

    if (SUCCEEDED(hr) && en) {
        TF_INPUTPROCESSORPROFILE p{};
        ULONG got = 0;
        while (en->Next(1, &p, &got) == S_OK && got == 1) {
            const wchar_t* type = p.dwProfileType == TF_PROFILETYPE_KEYBOARDLAYOUT ? L"KBD" : L"TIP";
            BSTR desc = nullptr;
            std::wstring d;
            if (SUCCEEDED(profiles->GetLanguageProfileDescription(p.clsid, p.langid,
                                                                 p.guidProfile, &desc)) &&
                desc) {
                d = desc;
                SysFreeString(desc);
            }
            wprintf(L"%ls lang=%04x clsid=%ls guid=%ls flags=%08x desc=%ls\n", type, p.langid,
                    GuidStr(p.clsid).c_str(), GuidStr(p.guidProfile).c_str(), p.dwFlags,
                    d.c_str());
        }
        en->Release();
    } else {
        wprintf(L"EnumProfiles 失败 %08lx\n", hr);
    }

    if (mgr) {
        TF_INPUTPROCESSORPROFILE cur{};
        if (SUCCEEDED(mgr->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD, &cur))) {
            wprintf(L"当前活动输入法：clsid=%ls guid=%ls lang=%04x\n",
                    GuidStr(cur.clsid).c_str(), GuidStr(cur.guidProfile).c_str(), cur.langid);
        } else {
            wprintf(L"GetActiveProfile 失败\n");
        }
        mgr->Release();
    }
    profiles->Release();
    CoUninitialize();
    return 0;
}
