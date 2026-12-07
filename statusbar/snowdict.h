// 雪翼五笔 · 图形化管理窗口（词库 / 新词管理 + 快捷键设置）
//
// 纯 Win32 控件，无第三方 UI 框架；与状态栏同进程，直接读写
// %APPDATA%\SnowWubi\user.dict.tsv 与 engine_state.json。
#pragma once

#include <windows.h>

#include <functional>
#include <string>

namespace snow { class ConfigFile; }

// focusNew=true 时把输入焦点放到「新增词条」的文本框（对应「新词管理」入口）
void ShowDictManager(HINSTANCE hinst, HWND owner,
                     const std::wstring& appdataDir, bool focusNew);

// 快捷键设置。onChanged 在用户点「应用 / 恢复默认」后回调，
// 由状态栏重新 RegisterHotKey 并给出冲突提示。
void ShowHotkeyDialog(HINSTANCE hinst, HWND owner, snow::ConfigFile* cfg,
                      const std::function<void()>& onChanged);
