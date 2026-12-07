// 雪翼五笔 · 版本号（唯一来源，安装器/输入法/状态栏/设置中心都读这里）
#pragma once

#define SNOWWUBI_VERSION_STR L"1.3.0"
#define SNOWWUBI_VERSION_NUM 10300

namespace snow {
inline constexpr const wchar_t* kVersion = SNOWWUBI_VERSION_STR;
}
using snow::kVersion;
