# 第三方声明

雪翼五笔 v1.3 是自研 Windows TSF 输入法，不再链接或捆绑 Weasel / librime。安装包内含的二进制为本项目的 TSF DLL、状态栏程序与两份自研格式词库。

## 86 五笔码表

基础 86 版五笔码表衍生自：

- 项目：`KyleBing/rime-wubi86-jidian`
- 许可：MIT License
- 版权：Copyright (c) Kyle Bing
- 原许可文件随发布包附带：`third_party/KyleBing-rime-wubi86-jidian-LICENSE.txt`

本项目在生成 `snowwubi.lex` 时对其进行了清洗、编码转换与二进制重排，未改变其 MIT 授权条件。

## 拼音码表

拼音词库 `snowpinyin.lex` 由本地 Rime 全拼码表（100,711 行）转换为自研 `SWP1` 二进制格式。上游拼音数据按原项目许可使用；若上游许可有变更，以原始码表附带许可为准。

## Weasel / librime

v1.1 及更早版本曾基于 Rime / Weasel 方案。**v1.3 安装包不包含 Weasel 或 librime 的二进制，也不与其链接。** 用户机器上若已安装 Weasel，互不影响。

## 反馈与商标

「雪翼五笔 / SnowWubi」为本项目产品名称。文中出现的其他产品名称仅用于兼容性说明，归各自权利人所有。
