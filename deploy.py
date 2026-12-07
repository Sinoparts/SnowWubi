"""把 build\\ 里的产物部署到安装目录。

DLL 被 explorer.exe 等进程映射时无法直接覆盖，这里改用"改名 + 写入新文件"的
热替换：旧映像继续服务已运行的进程，新启动的进程立刻用上新版本。
"""
import os
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
BUILD = os.path.join(HERE, "build")
ASSETS = os.path.join(HERE, "assets")
INSTALL = r"C:\Program Files\SnowWubi"
SOURCES = {
    "SnowWubiTSF.dll": BUILD,
    "snowreg.exe": BUILD,
    "snowwubi.lex": ASSETS,
}


def same_file(a, b):
    try:
        sa, sb = os.stat(a), os.stat(b)
        return sa.st_size == sb.st_size and int(sa.st_mtime) == int(sb.st_mtime)
    except OSError:
        return False


def replace(src, dst):
    if os.path.exists(dst) and same_file(src, dst):
        return "跳过（未变化）"
    try:
        shutil.copy2(src, dst)
        return "覆盖"
    except PermissionError:
        old = f"{dst}.old{int(time.time())}"
        try:
            os.rename(dst, old)
        except PermissionError:
            return "跳过（文件被占用，且内容有更新，需重启后生效）"
        shutil.copy2(src, dst)
        return f"热替换（旧文件 -> {os.path.basename(old)}）"


def main():
    if not os.path.isdir(INSTALL):
        os.makedirs(INSTALL, exist_ok=True)
    missing = [n for n, d in SOURCES.items() if not os.path.exists(os.path.join(d, n))]
    if missing:
        print("[x] 缺少产物:", ", ".join(missing))
        return 2

    for name, folder in SOURCES.items():
        src = os.path.join(folder, name)
        dst = os.path.join(INSTALL, name)
        print(f"[*] {name}: {replace(src, dst)}")

    exe = os.path.join(INSTALL, "snowreg.exe")
    dll = os.path.join(INSTALL, "SnowWubiTSF.dll")
    r = subprocess.run([exe, dll], capture_output=True, text=True, errors="replace")
    print("[*] 注册:", (r.stdout or "").strip().replace("\n", " | "))
    if r.returncode != 0:
        return 3

    print("[ok] 部署完成 ->", INSTALL)
    return 0


if __name__ == "__main__":
    sys.exit(main())
