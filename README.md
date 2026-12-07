# 雪翼五笔 SnowWubi v1.3

自研 Windows TSF 输入法：五笔 / ABC 拼音 / 五笔+拼音三种模式，免费、无广告、不联网。默认五笔优先，不占用 `Ctrl+C` / `Ctrl+V` 等常用组合键。

> 本仓库只含**源码与构建脚本**。安装包、词库二进制、测试用个人词库与构建产物不入库，避免把本机数据公开。单文件安装包请见发布包或 GitHub Releases（如已上传）。

## 功能

- 三种输入模式：五笔 / ABC 拼音 / 混输；默认混输，左 Shift 单击循环切换。
- 混输 1–3 码只出五笔；四码起拼音参与，排序硬优先级为「用户新词 > 五笔 > 拼音」。
- 拼音候选右侧显示五笔编码，五笔候选右侧显示拼音编码。
- 新词按 86 词组规则自动生成五笔码，并高频置顶。
- `Ctrl+空格` 中英切换（状态栏进程提供全局热键兜底）。
- 组码中符号键先上屏当前候选再输出符号。
- 词库管理器：增删、编辑、置顶锁定、导入导出、清空调频。
- 快捷键仅提供 `Ctrl/Alt + 标点` 两键组合，默认全关，不含任何 `Ctrl+字母`。
- 状态栏默认精简显示。

## 目录

```text
common/      配置层、类型与版本
engine/      五笔/拼音词库查询、用户词库、输入状态机
tsf/         TSF 文本服务、候选窗
statusbar/   状态栏、词库管理、快捷键设置
installer/   单文件安装/卸载器
tools/       词库生成、辅助工具
tests/       引擎单测、真机 harness 与 v1.3 探针
assets/      图标生成脚本（二进制图标不入库）
build.cmd    Windows 一键构建
```

## 构建

环境：Windows + MinGW-w64（GCC 16.2 / `windres`）、Python 3.10+。

```bat
build.cmd
```

脚本会编译 TSF DLL、状态栏程序、安装器与测试程序，并运行引擎单测。完整通过时输出 `EXITCODE=0`，单测应为 `通过 137 项，失败 0 项`。

### 缺少的二进制资源

以下文件由本机生成，不在仓库中；首次构建需要先准备：

| 文件 | 生成方式 |
|---|---|
| `assets/snowwubi.ico` | `python assets/make_icon.py` |
| `assets/snowwubi.lex` | `build.cmd` 会检查；由 86 五笔码表转换为 `SWX1` 格式 |
| `assets/snowpinyin.lex` | `python tools/build_pinyin_table.py <rime-pinyin-dict.yaml> assets/snowpinyin.lex` |
| `build/SnowWubiTSF.dll` 等 | 由 `build.cmd` 生成 |

发布用单文件安装包 `SnowWubiSetup.exe` 会把上述二进制作为 RCDATA 内嵌。

## 测试

```bat
build\engine_test.exe assets\snowwubi.lex assets\snowpinyin.lex build\test_user.dict.tsv
python tests\v13_probe.py
```

`v13_probe.py` 是 Windows 真机探针：临时用 HKCU COM 覆盖加载新 DLL，以 `SendInput` 实际按键并用 `WM_GETTEXT` 回读断言；退出时自动回滚注册表、临时词库与配置。**不要在共享或生产用户环境长期运行。**

## 安装

下载单文件安装包，右键「以管理员身份运行」。安装后重启已打开的程序或电脑，让旧进程卸载旧版 DLL 内存映像。

配置文件位置：

- `%APPDATA%\SnowWubi\engine_state.json`
- `%APPDATA%\SnowWubi\statusbar.json`
- `%APPDATA%\SnowWubi\user.dict.tsv`

## 已知限制

- `Ctrl+空格` 依赖状态栏进程运行。
- 拼音仅全拼 / 简拼 / 前缀权重，不支持模糊音与智能组词。
- 未提供 `update.json`，检查更新会提示无更新源。
- 覆盖升级、多显示器、高 DPI 与托盘菜单逐项点击仍需人工复核。

## 反馈

`sinopartsghana@gmail.com`

## 许可

MIT。详见 `LICENSE.txt` 与 `THIRD_PARTY_NOTICES.md`。
