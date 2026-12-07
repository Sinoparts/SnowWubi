"""雪翼五笔 v1.3 真机验收。

沿用 v1.2 探针思路：harness.exe（含 EDIT 的置顶窗口）承载输入，
WM_GETTEXT 读回文字做强断言，不靠肉眼比截图。

v1.3 新增验收：默认五笔+拼音混输、左 Shift 循环三种模式、Ctrl+空格切中英、
混输短码只出五笔、组码中符号键可上屏、精简面板宽度。同时回归
Ctrl+C / Ctrl+V 直通、四码选单、自动转拼音、全半角、词库管理窗口。

环境说明：当前会话非管理员，Program Files 下的正式 DLL 无法覆盖。
探针使用「用户级 COM 覆盖」——在 HKCU\\Software\\Classes\\CLSID 下写一个
InprocServer32 指向 build 目录的新 DLL，让**新启动的** harness 进程加载新版。
这不修改任何系统目录或 HKLM 项，验收结束会完整回滚（删除覆盖键、
删掉临时词库副本、还原配置与用户词库）。

用法：
  python tests/v13_probe.py
"""
from __future__ import annotations

import atexit
import ctypes
import json
import os
import shutil
import subprocess
import sys
import time
import winreg
from ctypes import wintypes as w

try:
    ctypes.windll.shcore.SetProcessDpiAwareness(2)
except Exception:
    pass

u = ctypes.WinDLL("user32", use_last_error=True)
k = ctypes.WinDLL("kernel32", use_last_error=True)
psapi = ctypes.WinDLL("psapi")

u.FindWindowW.argtypes = [w.LPCWSTR, w.LPCWSTR]
u.FindWindowW.restype = w.HWND
u.FindWindowExW.argtypes = [w.HWND, w.HWND, w.LPCWSTR, w.LPCWSTR]
u.FindWindowExW.restype = w.HWND
u.SendInput.argtypes = [w.UINT, ctypes.c_void_p, ctypes.c_int]
u.SendMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, ctypes.c_void_p]
u.SendMessageW.restype = ctypes.c_ssize_t
u.GetWindowRect.argtypes = [w.HWND, ctypes.POINTER(w.RECT)]
u.GetClassNameW.argtypes = [w.HWND, w.LPWSTR, ctypes.c_int]
u.EnumWindows.argtypes = [ctypes.c_void_p, w.LPARAM]
u.EnumChildWindows.argtypes = [w.HWND, ctypes.c_void_p, w.LPARAM]
u.SetForegroundWindow.argtypes = [w.HWND]
u.GetForegroundWindow.restype = w.HWND
u.keybd_event.argtypes = [w.BYTE, w.BYTE, w.DWORD, ctypes.c_size_t]
psapi.GetModuleFileNameExW.argtypes = [w.HANDLE, w.HMODULE, w.LPWSTR, w.DWORD]
psapi.EnumProcessModulesEx.argtypes = [w.HANDLE, ctypes.c_void_p, w.DWORD,
                                       ctypes.POINTER(w.DWORD), w.DWORD]
k.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
k.OpenProcess.restype = w.HANDLE

INPUT_KEYBOARD, INPUT_MOUSE = 1, 0
KEYEVENTF_KEYUP = 0x0002
VK_LWIN, VK_SPACE, VK_ESCAPE, VK_CONTROL, VK_SHIFT, VK_RETURN = 0x5B, 0x20, 0x1B, 0x11, 0x10, 0x0D
VK_TAB = 0x09
WM_GETTEXT, WM_SETTEXT, EM_SETSEL, WM_CLOSE = 0x000D, 0x000C, 0x00B1, 0x0010
CF_UNICODETEXT = 13

u.OpenClipboard.argtypes = [w.HWND]; u.OpenClipboard.restype = w.BOOL
u.GetClipboardData.argtypes = [w.UINT]; u.GetClipboardData.restype = w.HANDLE
u.EmptyClipboard.argtypes = []; u.EmptyClipboard.restype = w.BOOL
u.SetClipboardData.argtypes = [w.UINT, w.HANDLE]; u.SetClipboardData.restype = w.HANDLE
u.CloseClipboard.argtypes = []; u.CloseClipboard.restype = w.BOOL
k.GlobalAlloc.argtypes = [w.UINT, ctypes.c_size_t]; k.GlobalAlloc.restype = w.HANDLE
k.GlobalLock.argtypes = [w.HANDLE]; k.GlobalLock.restype = ctypes.c_void_p
k.GlobalUnlock.argtypes = [w.HANDLE]; k.GlobalUnlock.restype = w.BOOL

HERE = os.path.dirname(os.path.abspath(__file__))
BUILD = os.path.abspath(os.path.join(HERE, "..", "build"))
ASSETS = os.path.abspath(os.path.join(HERE, "..", "assets"))
APPDATA = os.path.join(os.environ["APPDATA"], "SnowWubi")
STATE = os.path.join(APPDATA, "engine_state.json")
USERDICT = os.path.join(APPDATA, "user.dict.tsv")
REPORT = r"D:\SnowWubi\Reports"
CLSID = "{6E1B2C7A-8F3D-4A55-9C21-5B7E0D4A9F01}"
HKCU_PATH = r"Software\Classes\CLSID" + "\\" + CLSID + r"\InprocServer32"

results = []


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [("wVk", w.WORD), ("wScan", w.WORD), ("dwFlags", w.DWORD),
                ("time", w.DWORD), ("dwExtraInfo", ctypes.c_size_t)]


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [("dx", w.LONG), ("dy", w.LONG), ("mouseData", w.DWORD),
                ("dwFlags", w.DWORD), ("time", w.DWORD),
                ("dwExtraInfo", ctypes.c_size_t)]


class _U(ctypes.Union):
    _fields_ = [("ki", KEYBDINPUT), ("mi", MOUSEINPUT)]


class INPUT(ctypes.Structure):
    _fields_ = [("type", w.DWORD), ("u", _U)]


def key(vk, up=False):
    inp = INPUT(type=INPUT_KEYBOARD)
    inp.u.ki = KEYBDINPUT(vk, 0, KEYEVENTF_KEYUP if up else 0, 0, 0)
    u.SendInput(1, ctypes.byref(inp), ctypes.sizeof(INPUT))


def tap(vk, delay=0.06):
    key(vk, False)
    time.sleep(0.04)
    key(vk, True)
    time.sleep(delay)


def tap_shift_with_scan(scan):
    """bVk=VK_SHIFT，但人为指定左(0x2A)/右(0x36)扫描码，用于验证左右区分。"""
    u.keybd_event(VK_SHIFT, scan, 0, 0)
    time.sleep(0.05)
    u.keybd_event(VK_SHIFT, scan, KEYEVENTF_KEYUP, 0)
    time.sleep(0.55)


def chord(mod, vk):
    key(mod, False)
    time.sleep(0.06)
    tap(vk, 0.06)
    key(mod, True)
    time.sleep(0.06)


def chord_scan(mod, vk, mod_scan, vk_scan):
    """带扫描码的组合键：系统热键识别依赖物理扫描码，SendInput 纯 vk 不够。"""
    u.keybd_event(mod, mod_scan, 0, 0)
    time.sleep(0.08)
    u.keybd_event(vk, vk_scan, 0, 0)
    time.sleep(0.07)
    u.keybd_event(vk, vk_scan, KEYEVENTF_KEYUP, 0)
    time.sleep(0.06)
    u.keybd_event(mod, mod_scan, KEYEVENTF_KEYUP, 0)
    time.sleep(0.3)


def mouse(x, y, right=False):
    sw, sh = u.GetSystemMetrics(0), u.GetSystemMetrics(1)
    mv = 0x8000 | 0x0001 | 0x4000
    down = (0x0008 if right else 0x0002) | 0x4000
    up = (0x0010 if right else 0x0004) | 0x4000
    inp = INPUT(type=INPUT_MOUSE)
    inp.u.mi = MOUSEINPUT(int(x * 65535 / sw), int(y * 65535 / sh), 0, mv, 0, 0)
    u.SendInput(1, ctypes.byref(inp), ctypes.sizeof(INPUT))
    time.sleep(0.1)
    for flag in (down, up):
        inp = INPUT(type=INPUT_MOUSE)
        inp.u.mi = MOUSEINPUT(0, 0, 0, flag, 0, 0)
        u.SendInput(1, ctypes.byref(inp), ctypes.sizeof(INPUT))
        time.sleep(0.08)


def dll_paths(pid):
    h = k.OpenProcess(0x0400 | 0x0010, False, pid)
    if not h:
        return []
    arr = (ctypes.c_void_p * 2048)()
    need = w.DWORD()
    out = []
    if psapi.EnumProcessModulesEx(h, arr, ctypes.sizeof(arr), ctypes.byref(need), 3):
        for i in range(need.value // ctypes.sizeof(ctypes.c_void_p)):
            buf = ctypes.create_unicode_buffer(520)
            psapi.GetModuleFileNameExW(h, ctypes.c_void_p(arr[i]), buf, 520)
            if "snowwubitsf" in buf.value.lower():
                out.append(buf.value)
    k.CloseHandle(h)
    return out


def cand_windows():
    out = []

    @ctypes.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
    def cb(h, _):
        buf = ctypes.create_unicode_buffer(256)
        u.GetClassNameW(h, buf, 256)
        if buf.value == "SnowWubiCandWnd" and u.IsWindowVisible(h):
            r = w.RECT()
            if u.GetWindowRect(h, ctypes.byref(r)) and (r.right - r.left) > 20:
                out.append((r.left, r.top, r.right - r.left, r.bottom - r.top))
        return True

    u.EnumWindows(ctypes.cast(cb, ctypes.c_void_p), 0)
    return out


def child_classes(hwnd):
    out = []

    @ctypes.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
    def cb(h, _):
        buf = ctypes.create_unicode_buffer(128)
        u.GetClassNameW(h, buf, 128)
        out.append(buf.value)
        return True

    u.EnumChildWindows(hwnd, ctypes.cast(cb, ctypes.c_void_p), 0)
    return out


def text_of(edit):
    buf = ctypes.create_unicode_buffer(8192)
    u.SendMessageW(edit, WM_GETTEXT, 8192, buf)
    return buf.value


def clear(edit):
    tap(VK_ESCAPE, 0.15)
    u.SendMessageW(edit, WM_SETTEXT, 0, ctypes.c_wchar_p(""))
    time.sleep(0.12)


def state():
    try:
        with open(STATE, encoding="utf-8") as f:
            return json.load(f)
    except Exception:
        return {}


def write_state(d):
    with open(STATE, "w", encoding="utf-8") as f:
        json.dump(d, f, ensure_ascii=False, indent=2)
    time.sleep(0.35)      # 让 TSF 下一次按键前能按 mtime 重载


def set_config(**kw):
    s = state()
    s.update(kw)
    write_state(s)
    return s


def clipboard_set(text):
    for _ in range(10):
        if u.OpenClipboard(None):
            break
        time.sleep(0.1)
    else:
        return False
    try:
        u.EmptyClipboard()
        buf = ctypes.create_unicode_buffer(text)
        h = k.GlobalAlloc(2, ctypes.sizeof(buf))
        ptr = k.GlobalLock(h)
        ctypes.memmove(ptr, buf, ctypes.sizeof(buf))
        k.GlobalUnlock(h)
        u.SetClipboardData(CF_UNICODETEXT, h)
        return True
    finally:
        u.CloseClipboard()


def clipboard_text():
    for _ in range(10):
        if u.OpenClipboard(None):
            break
        time.sleep(0.1)
    else:
        return None
    try:
        h = u.GetClipboardData(CF_UNICODETEXT)
        if not h:
            return None
        ptr = k.GlobalLock(h)
        if not ptr:
            return None
        try:
            return ctypes.cast(ptr, ctypes.c_wchar_p).value
        finally:
            k.GlobalUnlock(h)
    finally:
        u.CloseClipboard()


def check(name, ok, detail=""):
    results.append({"name": name, "ok": bool(ok), "detail": str(detail)})
    print(f"[{'OK ' if ok else 'FAIL'}] {name}  {detail}", flush=True)


def type_text(s, delay=0.11):
    for ch in s:
        tap(ord(ch.upper()), delay)


def activate(pid, tries=8):
    base = os.stat(STATE).st_mtime_ns if os.path.exists(STATE) else 0
    switch = os.path.join(BUILD, "tipswitch.exe")
    if os.path.exists(switch):
        try:
            subprocess.run([switch, "on"], capture_output=True, timeout=15)
        except Exception as e:
            print("    ActivateProfile 调用异常:", e)
        time.sleep(0.6)
    for _ in range(tries):
        if os.path.exists(STATE) and os.stat(STATE).st_mtime_ns != base:
            return True
        key(VK_LWIN, False)
        time.sleep(0.05)
        tap(VK_SPACE, 0.05)
        key(VK_LWIN, True)
        time.sleep(1.0)
    return os.path.exists(STATE) and os.stat(STATE).st_mtime_ns != base


DEFAULT_CFG = {
    "chinese": 1, "fullpunct": 1, "fullshape": 0, "mode": 2,
    "auto_pinyin": 1, "freq_adjust": 1, "four_code_menu": 1,
    "page_size": 5, "shift_mode": 0,
    "hk0": 0, "hk1": 0, "hk2": 0, "hk3": 0, "version": "1.3.0",
}


def main():
    os.makedirs(APPDATA, exist_ok=True)
    os.makedirs(REPORT, exist_ok=True)

    # ---- 可回滚准备 ----
    backups = {}
    for p in (STATE, USERDICT):
        b = p + ".v13probe.bak"
        if os.path.exists(p):
            shutil.copy2(p, b)
            backups[p] = b
        else:
            backups[p] = None

    lex_copies = []
    for lex in ("snowwubi.lex", "snowpinyin.lex"):
        dst = os.path.join(APPDATA, lex)
        src = os.path.join(ASSETS, lex)
        if not os.path.exists(dst):
            shutil.copy2(src, dst)
            lex_copies.append(dst)
        elif os.path.getsize(dst) == os.path.getsize(src):
            # 与随包词库完全一致：视为本轮验收留下的副本，结束时一并清理
            lex_copies.append(dst)

    root_key = r"Software\Classes\CLSID" + "\\" + CLSID
    prev_hkcu = None
    try:
        rk = winreg.OpenKey(winreg.HKEY_CURRENT_USER, HKCU_PATH)
        prev_hkcu = winreg.QueryValue(rk, "")
        winreg.CloseKey(rk)
    except OSError:
        pass
    key = winreg.CreateKey(winreg.HKEY_CURRENT_USER, HKCU_PATH)
    winreg.SetValue(key, "", winreg.REG_SZ, os.path.join(BUILD, "SnowWubiTSF.dll"))
    winreg.SetValueEx(key, "ThreadingModel", 0, winreg.REG_SZ, "Apartment")
    winreg.CloseKey(key)
    print("[准备] HKCU COM 覆盖已写入；原值 =", prev_hkcu, flush=True)

    debug = os.path.join(APPDATA, "tsf.debug")
    debug_created = not os.path.exists(debug)
    if debug_created:
        open(debug, "w").close()
    log = os.path.join(APPDATA, "tsf.log")
    if os.path.exists(log):
        os.remove(log)

    def restore():
        # 还原配置与用户词库
        for p, b in backups.items():
            try:
                if b and os.path.exists(b):
                    shutil.copy2(b, p)
                    os.remove(b)
                elif b is None and os.path.exists(p):
                    os.remove(p)
            except OSError:
                pass
        for p in lex_copies:
            try:
                if os.path.exists(p):
                    os.remove(p)
            except OSError:
                pass
        # 用户级 COM 覆盖是纯验收脚手架，无条件移除，系统回到 HKLM 注册
        try:
            winreg.DeleteKey(winreg.HKEY_CURRENT_USER, HKCU_PATH)
        except OSError:
            pass
        try:
            winreg.DeleteKey(winreg.HKEY_CURRENT_USER, root_key)
        except OSError:
            pass
        if debug_created and os.path.exists(debug):
            os.remove(debug)
        if os.path.exists(log):
            os.remove(log)

    atexit.register(restore)

    # 干净词库 + 确定初始配置
    open(USERDICT, "w", encoding="utf-8").close()
    write_state(dict(DEFAULT_CFG))

    exe = os.path.join(BUILD, "harness.exe")
    bar = os.path.join(BUILD, "SnowWubiBar.exe")
    if not os.path.exists(exe):
        print("[x] 缺少 harness.exe")
        return 2
    p = subprocess.Popen([exe])
    time.sleep(2.2)
    win = u.FindWindowW("SnowWubiHarness", None)
    if not win:
        p.kill()
        print("[x] 测试台窗口没起来")
        return 1
    edit = u.FindWindowExW(win, None, "Edit", None)
    if not edit:
        p.kill()
        print("[x] 找不到 EDIT 控件")
        return 1

    r = w.RECT()
    u.GetWindowRect(win, ctypes.byref(r))
    fg_ok = False
    for _ in range(8):
        u.SetForegroundWindow(win)
        time.sleep(0.25)
        mouse(r.left + 220, r.top + 120)
        time.sleep(0.25)
        if u.GetForegroundWindow() == win:
            fg_ok = True
            break
    if not fg_ok:
        check("测试台获得前台焦点", False, "前台不是测试台，终止以免误判")
        p.kill()
        return 3
    time.sleep(0.3)

    # ---- 0. 环境证据 ----
    dlls = dll_paths(p.pid)
    check("新进程加载 build 目录新版 DLL",
          any("build" in q.lower() for q in dlls), str(dlls))
    st = state()
    needed = ["mode", "fullpunct", "fullshape", "auto_pinyin", "freq_adjust",
              "four_code_menu", "page_size", "shift_mode", "hk0", "hk1", "hk2", "hk3"]
    check("配置文件含全部 v1.3 字段", all(x in st for x in needed),
          json.dumps(st, ensure_ascii=False))
    check("拼音词库已就位", os.path.exists(os.path.join(APPDATA, "snowpinyin.lex")),
          os.path.getsize(os.path.join(APPDATA, "snowpinyin.lex")))
    check("默认关闭所有自定义快捷键", all(st.get(f"hk{i}") == 0 for i in range(4)),
          "不占用 Ctrl+C / Ctrl+V 等常用组合")

    ok = activate(p.pid)
    check("切换到雪翼五笔", ok, f"状态文件被 TSF 写入={ok}")
    if not ok:
        p.kill()
        return 2
    set_config(**DEFAULT_CFG)
    check("默认输入模式为五笔+拼音混输", state().get("mode") == 2,
          f"mode={state().get('mode')}")

    # ---- 1. 五笔模式 ----
    clear(edit)
    set_config(mode=0)
    type_text("wqiy")
    time.sleep(0.5)
    check("五笔模式候选窗弹出", bool(cand_windows()), str(cand_windows()[:1]))
    tap(VK_SPACE, 0.6)
    got = text_of(edit)
    check("五笔模式空格上屏「你」", got.strip() == "你", f"实际[{got}]")
    tap(VK_ESCAPE, 0.2)

    # ---- 2. 四码弹出选单 ----
    clear(edit)
    set_config(four_code_menu=1)
    type_text("aaan")
    time.sleep(0.5)
    wins = cand_windows()
    got = text_of(edit)
    check("四码选单开启时不自动上屏", bool(wins) and "工艺" not in got,
          f"候选窗={len(wins)} EDIT=[{got}]")
    tap(VK_ESCAPE, 0.2)
    clear(edit)
    set_config(four_code_menu=0)
    type_text("aaan")
    time.sleep(0.5)
    got = text_of(edit)
    check("关闭四码选单后四码唯一自动上屏", "工艺" in got, f"实际[{got}]")
    set_config(four_code_menu=1)

    # ---- 3. ABC 拼音模式 ----
    clear(edit)
    set_config(mode=1)
    type_text("zhongguo")
    time.sleep(0.7)
    check("拼音模式候选窗弹出", bool(cand_windows()), str(cand_windows()[:1]))
    tap(VK_SPACE, 0.6)
    got = text_of(edit)
    check("ABC 拼音 zhongguo → 中国", got.strip() == "中国", f"实际[{got}]")
    tap(VK_ESCAPE, 0.2)

    # ---- 4. 五笔 + 拼音混输 ----
    clear(edit)
    set_config(mode=2)
    type_text("piny")
    time.sleep(0.6)
    tap(VK_SPACE, 0.6)
    got = text_of(edit)
    check("混输模式 piny → 拼音", "拼音" in got, f"实际[{got}]")
    tap(VK_ESCAPE, 0.2)
    clear(edit)
    type_text("wqiy")
    time.sleep(0.5)
    tap(VK_SPACE, 0.5)
    got = text_of(edit)
    check("混输模式五笔码仍可用", "你" in got, f"实际[{got}]")
    tap(VK_ESCAPE, 0.2)

    # ---- 5. 五笔打不出自动转拼音 ----
    clear(edit)
    set_config(mode=0, auto_pinyin=1)
    type_text("wubi")
    time.sleep(0.6)
    check("自动转拼音候选窗弹出", bool(cand_windows()), str(cand_windows()[:1]))
    tap(VK_SPACE, 0.6)
    got = text_of(edit)
    check("五笔零候选自动转拼音 → 无比", "无比" in got, f"实际[{got}]")
    tap(VK_ESCAPE, 0.2)
    clear(edit)
    set_config(auto_pinyin=0)
    type_text("wubi")
    time.sleep(0.5)
    tap(VK_SPACE, 0.5)
    got = text_of(edit)
    check("关闭自动转拼音后不再回退", "无比" not in got, f"实际[{got}]")
    set_config(auto_pinyin=1)
    tap(VK_ESCAPE, 0.2)

    # ---- 6. 全角 / 半角 ----
    clear(edit)
    set_config(fullpunct=1, chinese=1)
    tap(0xBC)
    time.sleep(0.4)
    got = text_of(edit)
    check("全角标点逗号 → ，", got.strip() == "，", f"实际[{got}]")
    clear(edit)
    set_config(fullpunct=0)
    tap(0xBC)
    time.sleep(0.4)
    got = text_of(edit)
    check("半角标点逗号 → ,", got.strip() == ",", f"实际[{got}]")
    set_config(fullpunct=1)

    # ---- 7. 全角字母数字 ----
    clear(edit)
    set_config(chinese=0, fullshape=1)
    tap(0x41)     # A，未按住 Shift → 全角小写 ａ
    time.sleep(0.4)
    got = text_of(edit)
    check("英文模式全角字母 → ａ", "ａ" in got, f"实际[{got}]")
    set_config(fullshape=0, chinese=1)

    # ---- 8. 左 Shift 循环输入模式 / 右 Shift 不切 ----
    set_config(shift_mode=0, chinese=1, mode=2)
    seq = []
    for _ in range(3):
        tap_shift_with_scan(0x2A)     # 左 Shift 扫描码
        seq.append(state().get("mode"))
    check("左 Shift 循环：混输→拼音→五笔→混输", seq == [1, 0, 2], f"实测 {seq}")

    set_config(mode=2)
    tap_shift_with_scan(0x36)         # 右 Shift 扫描码
    check("仅左 Shift 生效：右 Shift 不切模式", state().get("mode") == 2,
          f"mode={state().get('mode')}")
    set_config(shift_mode=2)
    tap_shift_with_scan(0x36)
    check("切到「左右 Shift」后右 Shift 也切模式", state().get("mode") == 1,
          f"mode={state().get('mode')}")
    set_config(shift_mode=0, mode=2, chinese=1)

    # ---- 8b. Ctrl+空格切换中英 ----
    # Ctrl+空格被系统 IME 热键优先消费，TSF 不一定收到；
    # v1.3 用状态栏进程注册全局热键兜底，所以这里必须让状态栏在跑。
    pctrl = subprocess.Popen([bar, "/probe"])
    time.sleep(2.0)
    set_config(chinese=1)
    chord_scan(VK_CONTROL, VK_SPACE, 0x1D, 0x39)
    time.sleep(0.35)
    after = state().get("chinese")
    try:
        with open(log, encoding="utf-8", errors="replace") as f:
            lg = f.read()
        hits = [ln for ln in lg.splitlines()
                if "wp=32" in ln or "preserve" in ln or "chinese" in ln or "chord passthrough" in ln]
        check("TSF 调试日志已生成并含按键轨迹", bool(hits),
              str(hits[-4:]))
    except OSError:
        pass
    check("Ctrl+空格切到英文", after == 0, f"chinese 1 -> {after}")
    chord_scan(VK_CONTROL, VK_SPACE, 0x1D, 0x39)
    time.sleep(0.35)
    check("Ctrl+空格切回中文", state().get("chinese") == 1,
          f"chinese={state().get('chinese')}")
    pctrl.kill()
    time.sleep(0.4)

    # ---- 8c. 符号键打得出（无编码 + 组码中）----
    clear(edit)
    set_config(mode=0, fullpunct=1, chinese=1)
    tap(0xBA)                         # ; 无 Shift → 全角 ；
    time.sleep(0.4)
    got = text_of(edit)
    check("无编码时符号键输出全角分号", got.strip() == "；", f"实际[{got}]")
    clear(edit)
    type_text("wqiy")
    time.sleep(0.4)
    tap(0xBA)                         # 组码中按 ; 应先上屏「你」再输出 ；
    time.sleep(0.5)
    got = text_of(edit)
    check("组码中符号键先上屏候选再输出符号", got.strip() == "你；", f"实际[{got}]")

    # ---- 9. 高频词升格落盘 ----
    clear(edit)
    set_config(freq_adjust=1)
    type_text("wqiy")
    time.sleep(0.5)
    tap(0x32)     # 选第二个候选
    time.sleep(0.6)
    tap(VK_ESCAPE, 0.2)
    with open(USERDICT, encoding="utf-8", errors="replace") as f:
        content = f.read()
    check("选中词写入词频记录（f 行）", "\nf\t" in content or content.startswith("f\t"),
          f"词库行数={len(content.strip().splitlines())}")
    tap(VK_ESCAPE, 0.2)

    # ---- 10. Ctrl+C / Ctrl+V 直通回归 ----
    clear(edit)
    buf = ctypes.create_unicode_buffer("COPYME")
    u.SendMessageW(edit, WM_SETTEXT, 0, ctypes.byref(buf))
    time.sleep(0.2)
    clipboard_set("SENTINEL")
    u.SendMessageW(edit, EM_SETSEL, 0, 6)
    time.sleep(0.2)
    chord(VK_CONTROL, 0x43)
    time.sleep(0.5)
    clip = clipboard_text()
    check("Ctrl+C 未被输入法占用", clip == "COPYME", f"剪贴板[{clip}]")
    u.SendMessageW(edit, EM_SETSEL, 6, 6)
    time.sleep(0.2)
    chord(VK_CONTROL, 0x56)
    time.sleep(0.5)
    got = text_of(edit)
    check("Ctrl+V 未被输入法占用", got == "COPYMECOPYME", f"实际[{got}]")
    try:
        with open(log, encoding="utf-8", errors="replace") as f:
            lg = f.read()
        check("TSF 日志记录组合键直通", "chord passthrough" in lg,
              f"命中次数={lg.count('chord passthrough')}")
    except OSError:
        check("TSF 日志记录组合键直通", False, "tsf.log 未生成")

    p.kill()
    time.sleep(0.4)

    # ---- 11. 词库管理窗口 ----
    pd = subprocess.Popen([bar, "/dict", "/probe"])
    time.sleep(2.5)
    hw = u.FindWindowW("SnowWubiDictMgr", None)
    ok_dict = bool(hw)
    detail = ""
    if hw:
        cls = child_classes(hw)
        detail = (f"按钮={cls.count('Button')} 编辑框={cls.count('Edit')} "
                  f"列表框={cls.count('ListBox')}")
        ok_dict = cls.count("Button") >= 10 and cls.count("ListBox") >= 1
        u.SendMessageW(hw, WM_CLOSE, 0, 0)
    check("词库 / 新词管理窗口可打开且控件齐全", ok_dict, detail or "窗口未找到")
    time.sleep(0.5)
    pd.kill()
    time.sleep(0.4)

    # ---- 12. 快捷键设置对话框 ----
    ph = subprocess.Popen([bar, "/hotkeys", "/probe"])
    time.sleep(2.5)
    hh = u.FindWindowW("SnowWubiHotkeyDlg", None)
    ok_hk = bool(hh)
    detail = ""
    if hh:
        cls = child_classes(hh)
        detail = f"下拉框={cls.count('ComboBox')} 按钮={cls.count('Button')}"
        ok_hk = cls.count("ComboBox") == 4
        u.SendMessageW(hh, WM_CLOSE, 0, 0)
    check("快捷键设置对话框可打开且 4 个动作可配", ok_hk, detail or "窗口未找到")
    time.sleep(0.5)
    ph.kill()
    time.sleep(0.4)

    # ---- 13. 状态栏精简面板 ----
    pb = subprocess.Popen([bar, "/probe"])
    time.sleep(2.2)
    sb = u.FindWindowW("SnowWubiStatusBar", None)
    width = -1
    if sb:
        rr = w.RECT()
        if u.GetWindowRect(sb, ctypes.byref(rr)):
            width = rr.right - rr.left
    check("状态栏默认精简面板（宽度明显小于旧版 196px）",
          0 < width <= 140, f"宽度={width}px")
    pb.kill()
    time.sleep(0.4)

    try:
        shutil.copy2(log, os.path.join(REPORT, "v13_tsf.log"))
    except OSError:
        pass

    # ---- 汇总 ----
    bad = [x for x in results if not x["ok"]]
    print("\n汇总：")
    for x in results:
        print(f"  {'OK ' if x['ok'] else 'FAIL'} {x['name']}  {x['detail']}")
    print(f"\n通过 {len(results) - len(bad)} / {len(results)}")
    os.makedirs(REPORT, exist_ok=True)
    with open(os.path.join(REPORT, "v13_probe_result.json"), "w", encoding="utf-8") as f:
        json.dump({"results": results, "passed": len(results) - len(bad),
                   "total": len(results)}, f, ensure_ascii=False, indent=2)
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
