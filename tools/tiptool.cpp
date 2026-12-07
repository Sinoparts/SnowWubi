// 开发期小工具：把雪翼五笔的 TIP 加进/移出当前用户的输入法列表。
// 走的是 input.dll 的 InstallLayoutOrTip / UninstallLayoutOrTip ——
// 微软给输入法安装程序用的正规接口，比改 Set-WinUserLanguageList 可靠：
// PowerShell 那条路会把"系统没认出来"的 TIP 直接过滤掉，还不报错。
//
// 用法：tiptool.exe add | remove | list
#include <windows.h>

#include <cstdio>
#include <string>

static const wchar_t* kTip =
    L"0804:{6E1B2C7A-8F3D-4A55-9C21-5B7E0D4A9F01}{8B3E5D12-7C4A-4E96-A1F3-2D9C6B0E7A45}";

using FnInstall = BOOL(WINAPI*)(LPCWSTR, DWORD);

// input.dll 没有单独的 UninstallLayoutOrTip，卸载靠 InstallLayoutOrTip 带标志位
static const DWORD kIlotUninstall = 0x00000001;

int wmain(int argc, wchar_t** argv) {
    const std::wstring cmd = argc > 1 ? argv[1] : L"list";
    HMODULE input = LoadLibraryW(L"input.dll");
    if (!input) {
        wprintf(L"load input.dll failed: %lu\n", GetLastError());
        return 2;
    }
    auto install = (FnInstall)GetProcAddress(input, "InstallLayoutOrTip");
    if (!install) {
        wprintf(L"missing InstallLayoutOrTip\n");
        return 3;
    }

    if (cmd == L"add") {
        // 0 = 只对当前用户生效；不需要重启，切换一次输入法就能看到
        const BOOL ok = install(kTip, 0);
        wprintf(L"InstallLayoutOrTip -> %d (err %lu)\n", ok, GetLastError());
        return ok ? 0 : 1;
    }
    if (cmd == L"remove") {
        const BOOL ok = install(kTip, kIlotUninstall);
        wprintf(L"InstallLayoutOrTip(UNINSTALL) -> %d (err %lu)\n", ok, GetLastError());
        return ok ? 0 : 1;
    }
    wprintf(L"tip = %s\n", kTip);
    return 0;
}
