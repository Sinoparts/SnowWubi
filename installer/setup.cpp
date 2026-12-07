// 雪翼五笔 · 安装/卸载程序
//
// 单文件分发：要装的东西全部作为 RCDATA 资源嵌在本 exe 里（见 setup.rc），
// 运行时释放到安装目录，不依赖任何外部安装框架。
//
// 用法：
//   SnowWubiSetup.exe               图形界面安装
//   SnowWubiSetup.exe /quiet        静默安装（返回码 0 成功）
//   SnowWubiSetup.exe /uninstall    图形界面卸载
//   SnowWubiSetup.exe /uninstall /quiet
//   SnowWubiSetup.exe /dir=D:\path  指定安装目录
//
// 卸载的目标目录从 HKLM 卸载项的 InstallLocation 读取，所以可以直接用下载来的
// setup.exe 卸载已安装的程序，不必先进入安装目录。
#include <windows.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <shlwapi.h>

#include <string>
#include <vector>
#include <wchar.h>   // _wcsicmp

#include "snow_version.h"

// ------------------------------------------------------------------ 资源与常量
enum {
    kResDll = 100,
    kResLex = 101,
    kResBar = 102,
    kResPinyin = 103,   // v1.2：ABC 拼音 / 混输词库
};

static const wchar_t* kAppName = L"雪翼五笔";
static const wchar_t* kDefaultDir = L"C:\\Program Files\\SnowWubi";
static const wchar_t* kUninstallKey =
    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\SnowWubi";

static HWND g_hwnd = nullptr;
static HWND g_status = nullptr;
static HWND g_progress = nullptr;
static HWND g_button = nullptr;
static bool g_finished = false;
static bool g_success = false;
static int  g_staleHosts = 0;

// ------------------------------------------------------------------ 小工具
static void Pump() {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (g_hwnd) UpdateWindow(g_hwnd);
}

static void Status(const wchar_t* text) {
    if (g_status) SetWindowTextW(g_status, text);
    Pump();
}

// 统计当前有多少进程仍加载着本产品 DLL。Windows 不会用磁盘上的新 DLL
// 替换进程内存里已加载的映像，这些进程会继续跑旧代码（例如吞掉 Ctrl+C）。
static int CountStaleHosts() {
    int n = 0;
    HANDLE ps = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (ps == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{}; pe.dwSize = sizeof(pe);
    if (Process32FirstW(ps, &pe)) {
        do {
            HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32,
                                                 pe.th32ProcessID);
            if (ms == INVALID_HANDLE_VALUE) continue;
            MODULEENTRY32W me{}; me.dwSize = sizeof(me);
            if (Module32FirstW(ms, &me)) {
                do {
                    if (_wcsicmp(me.szModule, L"SnowWubiTSF.dll") == 0) { ++n; break; }
                } while (Module32NextW(ms, &me));
            }
            CloseHandle(ms);
        } while (Process32NextW(ps, &pe));
    }
    CloseHandle(ps);
    return n;
}

// 留一个一次性标记，状态栏下次启动时据此提醒用户重启应用 / 电脑。
static void WriteUpgradeNotice(int hosts) {
    wchar_t buf[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, buf))) return;
    const std::wstring dir = std::wstring(buf) + L"\\SnowWubi";
    CreateDirectoryW(dir.c_str(), nullptr);
    HANDLE f = CreateFileW((dir + L"\\upgrade_pending.flag").c_str(), GENERIC_WRITE, 0,
                           nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    const std::string s = std::to_string(hosts);
    DWORD written = 0;
    WriteFile(f, s.c_str(), (DWORD)s.size(), &written, nullptr);
    CloseHandle(f);
}

static void Progress(int pct) {
    if (g_progress) SendMessageW(g_progress, PBM_SETPOS, (WPARAM)pct, 0);
    Pump();
}

static bool ResourceToFile(int id, const std::wstring& path) {
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!r) return false;
    const DWORD size = SizeofResource(nullptr, r);
    HGLOBAL g = LoadResource(nullptr, r);
    if (!g) return false;
    const void* data = LockResource(g);
    if (!data) return false;

    const std::wstring tmp = path + L".new";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(f, data, size, &written, nullptr);
    CloseHandle(f);
    if (!ok || written != size) {
        DeleteFileW(tmp.c_str());
        return false;
    }

    // 目标可能被 explorer.exe 映射着：允许"改名腾位 + 写入新文件"的热替换，
    // 旧文件排进重启删除队列，重启后自动清掉，不留垃圾。
    if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;

    const std::wstring old = path + L".old";
    DeleteFileW(old.c_str());
    if (MoveFileExW(path.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            MoveFileExW(old.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
            return true;
        }
    }

    // 连改名都失败：说明目标被旧版 DLL 以独占方式打开（词库就是这样）。
    // 把新文件排进重启替换队列，本次安装继续 —— 不能因为一个数据文件
    // 让整个升级失败，用户重启后自然换成新版。
    if (MoveFileExW(tmp.c_str(), path.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_DELAY_UNTIL_REBOOT)) {
        return true;
    }
    DeleteFileW(tmp.c_str());
    return false;
}

static bool RegisterDll(const std::wstring& dllPath, bool unregister) {
    HMODULE mod = LoadLibraryExW(dllPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!mod) return false;
    using Fn = HRESULT(WINAPI*)();
    auto fn = reinterpret_cast<Fn>(
        GetProcAddress(mod, unregister ? "DllUnregisterServer" : "DllRegisterServer"));
    bool ok = false;
    if (fn) ok = SUCCEEDED(fn());
    FreeLibrary(mod);
    return ok;
}

static void KillBar() {
    // 状态栏是自己写的，按映像名结束即可；不碰用户的其它进程。
    std::wstring cmd = L"taskkill /IM SnowWubiBar.exe /F";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(0);
    if (CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                       nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

static std::wstring StartMenuDir() {
    wchar_t buf[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_COMMON_PROGRAMS, nullptr, 0, buf))) return L"";
    std::wstring dir = std::wstring(buf) + L"\\" + kAppName;
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

static bool MakeShortcut(const std::wstring& lnk, const std::wstring& target,
                         const std::wstring& args, const std::wstring& desc) {
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IShellLinkW, (void**)&link))) {
        return false;
    }
    link->SetPath(target.c_str());
    if (!args.empty()) link->SetArguments(args.c_str());
    link->SetDescription(desc.c_str());

    IPersistFile* file = nullptr;
    bool ok = false;
    if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, (void**)&file))) {
        ok = SUCCEEDED(file->Save(lnk.c_str(), TRUE));
        file->Release();
    }
    link->Release();
    return ok;
}

static void WriteUninstallEntry(const std::wstring& dir, const std::wstring& uninstaller) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kUninstallKey, 0, nullptr, 0,
                        KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return;
    }
    auto str = [&](const wchar_t* name, const std::wstring& v) {
        RegSetValueExW(key, name, 0, REG_SZ, (const BYTE*)v.c_str(),
                       (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    };
    auto dword = [&](const wchar_t* name, DWORD v) {
        RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE*)&v, sizeof v);
    };

    str(L"DisplayName", std::wstring(kAppName) + L" 五笔输入法");
    str(L"DisplayVersion", kVersion);
    str(L"Publisher", L"鹏城信息");
    str(L"InstallLocation", dir);
    str(L"DisplayIcon", dir + L"\\SnowWubiBar.exe");
    str(L"UninstallString", L"\"" + uninstaller + L"\" /uninstall");
    str(L"QuietUninstallString", L"\"" + uninstaller + L"\" /uninstall /quiet");
    dword(L"NoModify", 1);
    dword(L"NoRepair", 1);
    RegCloseKey(key);
}

static bool StartBar(const std::wstring& dir) {
    const std::wstring exe = dir + L"\\SnowWubiBar.exe";
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    HINSTANCE r = ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL);
    return (INT_PTR)r > 32;
}

// ------------------------------------------------------------------ 安装
static bool DoInstall(const std::wstring& dir, bool quiet) {
    (void)quiet;
    Status(L"正在准备…");
    Progress(5);
    KillBar();

    Status(L"创建安装目录…");
    if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        Status(L"无法创建安装目录，请检查权限。");
        return false;
    }
    Progress(15);

    Status(L"释放输入法组件…");
    if (!ResourceToFile(kResDll, dir + L"\\SnowWubiTSF.dll")) {
        Status(L"写入 SnowWubiTSF.dll 失败。请关闭正在使用输入法的程序后重试。");
        return false;
    }
    Progress(35);
    if (!ResourceToFile(kResLex, dir + L"\\snowwubi.lex")) {
        Status(L"写入词库 snowwubi.lex 失败。");
        return false;
    }
    Progress(50);
    if (!ResourceToFile(kResPinyin, dir + L"\\snowpinyin.lex")) {
        Status(L"写入拼音词库 snowpinyin.lex 失败。");
        return false;
    }
    Progress(55);
    if (!ResourceToFile(kResBar, dir + L"\\SnowWubiBar.exe")) {
        Status(L"写入状态栏 SnowWubiBar.exe 失败。");
        return false;
    }
    Progress(65);

    Status(L"注册输入法…");
    // DllRegisterServer 里已经把 TIP 写进 CTF、并把自己加进当前用户的中文
    // 输入法列表（HKCU\Control Panel\International\User Profile）。
    // 这里再用 PowerShell 走一遍 Set-WinUserLanguageList 是没用的：
    // 系统会拿那张表做校验，表里没有就直接丢弃，还照样返回成功。
    if (!RegisterDll(dir + L"\\SnowWubiTSF.dll", false)) {
        Status(L"注册输入法失败（需要管理员权限）。");
        return false;
    }
    Progress(85);

    Status(L"创建快捷方式…");
    const std::wstring menu = StartMenuDir();
    if (!menu.empty()) {
        MakeShortcut(menu + L"\\雪翼五笔状态栏.lnk", dir + L"\\SnowWubiBar.exe", L"",
                     L"显示/隐藏雪翼五笔桌面状态栏");
        MakeShortcut(menu + L"\\卸载雪翼五笔.lnk", dir + L"\\uninstall.exe", L"/uninstall",
                     L"卸载雪翼五笔输入法");
    }
    Progress(92);

    Status(L"写入卸载信息…");
    WriteUninstallEntry(dir, dir + L"\\uninstall.exe");

    // 把自己复制成 uninstall.exe，控制面板里的卸载项直接指向它。
    // 覆盖写：升级安装时旧版卸载器必须被换成本次的新版本，否则版本会错位。
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const std::wstring uninst = dir + L"\\uninstall.exe";
    if (_wcsicmp(self, uninst.c_str()) != 0) {
        if (!CopyFileW(self, uninst.c_str(), FALSE)) {
            DeleteFileW(uninst.c_str());
            CopyFileW(self, uninst.c_str(), FALSE);
        }
    }

    // 顺序很重要：必须先检测并写标记，再启动状态栏，状态栏启动时才会读到并弹提示。
    // GUI 安装只在完成页提示；/quiet 安装没有界面，交给状态栏弹一次。
    g_staleHosts = CountStaleHosts();
    if (g_staleHosts > 0 && quiet) WriteUpgradeNotice(g_staleHosts);

    Status(L"启动状态栏…");
    StartBar(dir);
    Progress(100);
    return true;
}

// ------------------------------------------------------------------ 卸载

// 卸载时的目标目录不能靠"自身所在目录"推断 —— 用户/维护者完全可能直接从
// 下载目录、构建目录跑 setup.exe 去卸载已经装好的程序。解析顺序：
//   1) 卸载注册表里的 InstallLocation（安装时写入，最权威）
//   2) 默认安装目录
//   3) 自身所在目录（兜底：绿色部署 / 注册表已损坏）
static std::wstring ReadInstallLocation() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kUninstallKey, 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return L"";
    }
    wchar_t buf[1024]{};
    DWORD size = sizeof(buf) - sizeof(wchar_t);
    DWORD type = 0;
    std::wstring out;
    if (RegQueryValueExW(key, L"InstallLocation", nullptr, &type, (BYTE*)buf, &size) ==
            ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && buf[0]) {
        out = buf;
    }
    RegCloseKey(key);
    while (!out.empty() && (out.back() == L'\\' || out.back() == L'/')) out.pop_back();
    return out;
}

static bool PathExists(const std::wstring& p) {
    return !p.empty() && GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static bool DirHasProduct(const std::wstring& dir) {
    if (dir.empty()) return false;
    return PathExists(dir + L"\\SnowWubiTSF.dll") || PathExists(dir + L"\\SnowWubiBar.exe") ||
           PathExists(dir + L"\\uninstall.exe") || PathExists(dir + L"\\snowwubi.lex");
}

// 解析待卸载的安装目录。绝不盲信"自身所在目录"：从构建目录/下载目录直接跑
// setup.exe 去卸载时，那就是源码目录，删下去是灾难。判定顺序：
//   1) 卸载注册表里的 InstallLocation（只有本安装器会写，最可信）
//   2) 默认安装目录，但必须能认出是本产品的目录
//   3) 自身所在目录，仅当自己就叫 uninstall.exe（说明确实装在本地）
// 都认不出就返回空串，调用方按"未安装"处理，一个文件都不动。
static std::wstring ResolveInstallDir() {
    const std::wstring fromReg = ReadInstallLocation();
    if (PathExists(fromReg)) return fromReg;
    if (DirHasProduct(kDefaultDir)) return kDefaultDir;

    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring full(self);
    const size_t pos = full.find_last_of(L'\\');
    const std::wstring name = (pos == std::wstring::npos) ? full : full.substr(pos + 1);
    const std::wstring selfDir = (pos == std::wstring::npos) ? L"" : full.substr(0, pos);
    if (_wcsicmp(name.c_str(), L"uninstall.exe") == 0 && DirHasProduct(selfDir)) return selfDir;
    return L"";
}

// 删一个文件：被占用就改名腾出原名（立即从磁盘"消失"，输入法再也不会加载它），
// 再把改名后的实体排进重启删除队列。
// 已经是 .del 的（之前卸载留下的墓碑）不再改名 —— 反复改名会变成 .del.del 永久的垃圾，
// 只尝试删除并刷新重启队列。
static bool RemoveFileHard(const std::wstring& path) {
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return true;

    const bool isTomb = path.size() > 4 && path.compare(path.size() - 4, 4, L".del") == 0;
    if (DeleteFileW(path.c_str())) return true;
    if (isTomb) return MoveFileExW(path.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT) != FALSE;

    const std::wstring tomb = path + L".del";
    DeleteFileW(tomb.c_str());
    if (MoveFileExW(path.c_str(), tomb.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        MoveFileExW(tomb.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        return true;
    }
    // 绝不排队"重启删除正式路径"：用户很可能卸载后立刻重装，那条延迟删除
    // 会在重启时把刚装好的新文件一起删掉。宁可留一个旧文件，由下面
    // 目录级的延迟删除兜底（RemoveDirectory 对非空目录会失败，不会误删）。
    return false;
}

// 卸载时清理 .old / .del / .new 垃圾：直接删，删不掉就排进重启队列。
// 不能复用 RemoveFileHard —— 它对已叫 .del 的文件再改名会滚出 .del.del 无限链。
static bool RemoveJunk(const std::wstring& path) {
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return true;
    if (DeleteFileW(path.c_str())) return true;
    return MoveFileExW(path.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT) != FALSE;
}

static bool DoUninstall(bool quiet) {
    (void)quiet;
    const std::wstring dir = ResolveInstallDir();
    if (dir.empty()) {
        // 找不到任何可信的安装位置 —— 宁可什么都不做，也不能瞎删
        Status(L"没有找到已安装的雪翼五笔，无需卸载。\n\n"
               L"如果想彻底清理，请手动删除安装目录，并运行一次安装程序重新注册后再卸载。");
        Progress(100);
        return true;
    }

    Status(L"停止状态栏…");
    Progress(10);
    KillBar();

    Status(L"反注册输入法…");
    // DllUnregisterServer 里会同时把自己从当前用户的输入法列表中摘掉
    RegisterDll(dir + L"\\SnowWubiTSF.dll", true);

    // 兜底：卸载时加载的是"安装目录里那一版"DLL，若用户从旧版本升级，
    // 旧版反注册用 RegDeleteKeyW 删不掉带 Category/LanguageProfile 子键的
    // CTF TIP 键，会留下幽灵输入法。安装器自己递归清一次，不依赖 DLL 版本。
    RegDeleteTreeW(HKEY_LOCAL_MACHINE,
                   L"SOFTWARE\\Microsoft\\CTF\\TIP\\{6E1B2C7A-8F3D-4A55-9C21-5B7E0D4A9F01}");
    RegDeleteTreeW(HKEY_LOCAL_MACHINE,
                   L"SOFTWARE\\Classes\\CLSID\\{6E1B2C7A-8F3D-4A55-9C21-5B7E0D4A9F01}");
    Progress(50);

    Status(L"清理快捷方式与注册表…");
    const std::wstring menu = StartMenuDir();
    if (!menu.empty()) {
        DeleteFileW((menu + L"\\雪翼五笔状态栏.lnk").c_str());
        DeleteFileW((menu + L"\\卸载雪翼五笔.lnk").c_str());
        RemoveDirectoryW(menu.c_str());
    }
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, kUninstallKey);
    Progress(70);

    Status(L"删除程序文件…");
    // 最后一道保险：目录里必须能认出本产品的文件才允许动删除逻辑
    if (!DirHasProduct(dir)) {
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, kUninstallKey);
        RemoveDirectoryW(dir.c_str());
        Status(L"卸载完成。个人词库已保留在 %APPDATA%\\SnowWubi，重新安装后仍在。");
        Progress(100);
        return true;
    }
    // TSF 的 DLL 常驻在 explorer.exe 等宿主进程里，刚撤掉 TIP 时还可能握着句柄。
    // 重试几轮（每轮 250ms）能救回大部分"其实只是慢了一步"的情况；
    // 真删不掉的交给重启队列，绝不留下可见的半截文件。
    bool clean = false;
    for (int round = 0; round < 6 && !clean; ++round) {
        if (round) Sleep(250);

        const wchar_t* files[] = {L"\\SnowWubiTSF.dll", L"\\snowwubi.lex",
                                  L"\\snowpinyin.lex", L"\\SnowWubiBar.exe",
                                  L"\\snowreg.exe"};
        for (const wchar_t* f : files) RemoveFileHard(dir + f);

        // 升级热替换留下的 .old / .old<随机数> / .del / .new 全部清掉。
        // 先快照文件名，避免边遍历边改名。
        std::vector<std::wstring> junk;
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                const std::wstring name = fd.cFileName;
                if (name.find(L".old") != std::wstring::npos ||
                    name.find(L".new") != std::wstring::npos ||
                    (name.size() > 4 && name.compare(name.size() - 4, 4, L".del") == 0)) {
                    junk.push_back(name);
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        for (const std::wstring& name : junk) RemoveJunk(dir + L"\\" + name);

        // 目录里只剩 .del（等重启删）也算干净
        clean = true;
        h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                const std::wstring name = fd.cFileName;
                if (name.size() > 4 && name.compare(name.size() - 4, 4, L".del") == 0) continue;
                if (_wcsicmp(name.c_str(), L"uninstall.exe") == 0) continue;
                clean = false;
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    Progress(90);

    // 用户词库在 %APPDATA%\SnowWubi，属于用户数据，卸载默认不动它。
    // 但安装目录应该整个消失 —— 先试着删自身副本，再删空目录。
    const bool selfInside = [&] {
        wchar_t self[MAX_PATH]{};
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        std::wstring d(self);
        const size_t pos = d.find_last_of(L'\\');
        if (pos != std::wstring::npos) d = d.substr(0, pos);
        return _wcsicmp(d.c_str(), dir.c_str()) == 0;
    }();

    if (!selfInside) RemoveFileHard(dir + L"\\uninstall.exe");
    bool dirGone = false;
    for (int round = 0; round < 8 && !dirGone; ++round) {
        dirGone = RemoveDirectoryW(dir.c_str()) != FALSE;
        if (!dirGone) Sleep(250);
    }
    if (!dirGone) {
        // 只排一次「重启删目录」，不要在每轮重试里反复堆同一条。
        // RemoveDirectory 对非空目录会失败，因此卸载后立刻重装不会误删新文件。
        MoveFileExW(dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    }
    if (dirGone || selfInside) {
        // selfInside 时目录里只剩正在运行的 uninstall.exe，交给下面的延迟命令收尾
        Status(L"卸载完成。个人词库已保留在 %APPDATA%\\SnowWubi，重新安装后仍在。");
    } else {
        Status(L"卸载完成。个别文件正被正在运行的程序占用，重启后会自动清除。\n"
               L"个人词库已保留在 %APPDATA%\\SnowWubi，重新安装后仍在。");
    }

    // 自删：本进程正跑在安装目录里时，把"删自己 + 删空目录"一起交给退出后的延迟命令
    if (selfInside) {
        std::wstring cmd = L"cmd.exe /c ping 127.0.0.1 -n 3 >nul & del /f /q \"" +
                           (dir + L"\\uninstall.exe") + L"\" & rd \"" + dir + L"\" 2>nul";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};
        std::vector<wchar_t> buf(cmd.begin(), cmd.end());
        buf.push_back(0);
        if (CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                           nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    Progress(100);
    return true;
}

// ------------------------------------------------------------------ 界面
static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
            CreateWindowExW(0, L"STATIC", kAppName,
                            WS_CHILD | WS_VISIBLE | SS_LEFT,
                            22, 18, 500, 26, h, nullptr, nullptr, nullptr);
            HWND title = GetWindow(h, GW_CHILD);
            HFONT big = CreateFontW(-22, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET,
                                    0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
            SendMessageW(title, WM_SETFONT, (WPARAM)big, TRUE);

            g_status = CreateWindowExW(0, L"STATIC", L"准备中…",
                                       WS_CHILD | WS_VISIBLE | SS_LEFT,
                                       22, 62, 500, 90, h, nullptr, nullptr, nullptr);
            SendMessageW(g_status, WM_SETFONT, (WPARAM)font, TRUE);

            g_progress = CreateWindowExW(0, PROGRESS_CLASSW, nullptr,
                                         WS_CHILD | WS_VISIBLE,
                                         22, 165, 500, 18, h, nullptr, nullptr, nullptr);
            SendMessageW(g_progress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

            g_button = CreateWindowExW(0, L"BUTTON", L"关闭",
                                       WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                       440, 200, 82, 28, h, (HMENU)1, nullptr, nullptr);
            SendMessageW(g_button, WM_SETFONT, (WPARAM)font, TRUE);
            EnableWindow(g_button, FALSE);
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wp) == 1) DestroyWindow(h);
            return 0;
        case WM_CLOSE:
            if (!g_finished) return 0;      // 安装中不允许关闭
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

static void RunUi(bool uninstall, const std::wstring& dir) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"SnowWubiSetup";
    RegisterClassExW(&wc);

    RECT rc{0, 0, 544, 330};
    AdjustWindowRect(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE);
    g_hwnd = CreateWindowExW(0, L"SnowWubiSetup",
                             uninstall ? L"卸载雪翼五笔" : L"安装雪翼五笔",
                             WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                             CW_USEDEFAULT, CW_USEDEFAULT,
                             rc.right - rc.left, rc.bottom - rc.top,
                             nullptr, nullptr, wc.hInstance, nullptr);
    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);

    SetWindowTextW(GetWindow(g_hwnd, GW_CHILD),
                   uninstall ? L"卸载雪翼五笔"
                             : (std::wstring(L"安装雪翼五笔 ") + snow::kVersion).c_str());

    g_success = uninstall ? DoUninstall(false) : DoInstall(dir, false);
    g_finished = true;
    if (!uninstall) {
        if (g_success) {
            std::wstring done =
                L"安装完成。\n\n按 Win+空格 切换到「雪翼五笔」即可使用。\n"
                L"中文状态下单击 Shift 切换中英，Tab 续段 / 回车完成造词，右键候选可置顶/删词。\n"
                L"Ctrl+C / Ctrl+V 等系统快捷键完全不受影响。\n"
                L"遇到问题请发邮件到 sinopartsghana@gmail.com。";
            if (g_staleHosts > 0) {
                done += L"\n\n⚠ 检测到 " + std::to_wstring(g_staleHosts) +
                        L" 个已打开的程序仍在运行旧版输入法组件。\n"
                        L"新功能（含 Ctrl+C / Ctrl+V 直通）需关闭重开这些程序，或重启电脑后生效。\n"
                        L"临时办法：单击 Shift 切到英文模式，再复制粘贴。";
            }
            Status(done.c_str());
        } else {
            Status(L"安装未完成，请查看上面的提示。");
        }
    }
    SetWindowTextW(g_button, g_success ? L"完成" : L"关闭");
    EnableWindow(g_button, TRUE);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

// ------------------------------------------------------------------ 入口
static bool IsElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION el{};
    DWORD size = sizeof(el);
    const bool ok = GetTokenInformation(token, TokenElevation, &el, size, &size) &&
                    el.TokenIsElevated != 0;
    CloseHandle(token);
    return ok;
}

// 装到 Program Files、写 HKLM 都要管理员。这里自己判断：
// 已经提权的会话直接干活（不弹 UAC），没提权才带 runas 重新拉起自己。
static void RelaunchElevated(const std::wstring& args) {
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.lpVerb = L"runas";
    sei.lpFile = self;
    sei.lpParameters = args.empty() ? nullptr : args.c_str();
    sei.nShow = SW_SHOWNORMAL;
    ShellExecuteExW(&sei);
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    bool uninstall = false;
    bool quiet = false;
    std::wstring dir = kDefaultDir;
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        if (a == L"/uninstall" || a == L"-uninstall") uninstall = true;
        else if (a == L"/quiet" || a == L"-quiet" || a == L"/s") quiet = true;
        else if (a.rfind(L"/dir=", 0) == 0) dir = a.substr(5);
    }
    std::wstring argLine;
    for (int i = 1; i < argc; ++i) {
        if (!argLine.empty()) argLine += L' ';
        argLine += L'"';
        argLine += argv[i];
        argLine += L'"';
    }
    if (argv) LocalFree(argv);

    if (!IsElevated()) {
        RelaunchElevated(argLine);
        return 0;
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    int rc = 0;
    if (quiet) {
        rc = (uninstall ? DoUninstall(true) : DoInstall(dir, true)) ? 0 : 1;
    } else {
        RunUi(uninstall, dir);
        rc = g_success ? 0 : 1;
    }
    CoUninitialize();
    return rc;
}
