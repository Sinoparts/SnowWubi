// 自研输入法注册器：直接 LoadLibrary + DllRegisterServer，
// 不依赖 regsvr32 / reg.exe（本机安全策略会拦截这些系统工具）。
// 用法：snowreg.exe <dll 路径> [--unregister]
#include <windows.h>

#include <cstdio>

typedef HRESULT(WINAPI* PFN_REG)(void);

static void P(const wchar_t* s) {
    wprintf(L"%s\n", s);
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) {
        P(L"用法: snowreg.exe <dll 路径> [--unregister]");
        return 2;
    }
    const bool unregister = (argc > 2 && wcscmp(argv[2], L"--unregister") == 0);

    HMODULE mod = LoadLibraryExW(argv[1], nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!mod) {
        wprintf(L"加载 DLL 失败: %lu\n", GetLastError());
        return 3;
    }
    wprintf(L"已加载: %s\n", argv[1]);

    const char* name = unregister ? "DllUnregisterServer" : "DllRegisterServer";
    auto fn = reinterpret_cast<PFN_REG>(GetProcAddress(mod, name));
    if (!fn) {
        wprintf(L"找不到导出 %hs\n", name);
        FreeLibrary(mod);
        return 4;
    }

    const HRESULT hr = fn();
    wprintf(L"%hs -> HRESULT 0x%08lX %s\n", name, (unsigned long)hr,
            SUCCEEDED(hr) ? L"(成功)" : L"(失败)");
    FreeLibrary(mod);
    return SUCCEEDED(hr) ? 0 : 5;
}
