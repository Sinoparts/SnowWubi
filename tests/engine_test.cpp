// 雪翼五笔 v1.3 引擎单元测试：不依赖任何输入法框架，纯查表 / 状态机 / 词库 / 配置
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "snow_engine.h"

static int g_fail = 0;
static int g_pass = 0;

static void P(const std::wstring& s) {
    if (s.empty()) return;
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string u(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), u.data(), n, nullptr, nullptr);
    fwrite(u.data(), 1, u.size(), stdout);
    fflush(stdout);
}

static void PL(const std::wstring& s) { P(s + L"\n"); }

#define CHECK(cond, msg)                                                     \
    do {                                                                     \
        if (cond) {                                                          \
            ++g_pass;                                                        \
        } else {                                                             \
            ++g_fail;                                                        \
            PL(std::wstring(L"  [FAIL] ") + msg + L"  (第 " +                \
               std::to_wstring(__LINE__) + L" 行)");                         \
        }                                                                    \
    } while (0)

static std::wstring Join(const std::vector<snow::Candidate>& v, size_t n = 6) {
    std::wstring s;
    for (size_t i = 0; i < v.size() && i < n; ++i) {
        if (i) s += L"/";
        s += v[i].text;
    }
    return s;
}

static void Type(snow::Engine& e, const std::wstring& code, std::wstring* commit) {
    e.Reset();
    for (wchar_t ch : code) e.HandleChar(ch, commit);
}

int wmain(int argc, wchar_t** argv) {
    const std::wstring lex  = (argc > 1) ? argv[1] : L"D:\\SnowWubi\\IME\\assets\\snowwubi.lex";
    const std::wstring py   = (argc > 2) ? argv[2] : L"D:\\SnowWubi\\IME\\assets\\snowpinyin.lex";
    const std::wstring user = (argc > 3) ? argv[3] : L"D:\\SnowWubi\\IME\\build\\test_user.dict.tsv";

    DeleteFileW(user.c_str());

    snow::Engine eng;
    std::wstring err;
    PL(L"[1] 加载五笔 + 拼音词库");
    const bool ok = eng.Init(lex, py, user, &err);
    CHECK(ok, L"词库加载成功");
    if (!ok) { PL(L"    错误: " + err); return 1; }
    PL(L"    五笔码条 " + std::to_wstring(eng.lex().entry_count()) +
       L"  拼音码条 " + std::to_wstring(eng.pinyin().entry_count()));
    CHECK(eng.lex().entry_count() > 70000, L"五笔码条 > 70000");
    CHECK(eng.pinyinAvailable(), L"拼音词库已加载");
    CHECK(eng.pinyin().entry_count() > 50000, L"拼音码条 > 50000");

    PL(L"[2] 五笔精确查询");
    std::vector<snow::Candidate> c;
    eng.lex().Query(L"wqiy", &c);
    PL(L"    wqiy -> " + Join(c));
    CHECK(!c.empty() && c[0].text == L"你", L"wqiy 首选是「你」");
    c.clear();
    eng.lex().Query(L"a", &c);
    CHECK(!c.empty() && c[0].text == L"工", L"单码 a 首选是「工」");
    c.clear();
    eng.lex().Query(L"zzzz", &c);
    CHECK(c.empty(), L"非法编码无候选");

    PL(L"[3] 状态机：逐键输入 wqiy");
    std::wstring commit;
    for (wchar_t ch : std::wstring(L"wqiy")) {
        commit.clear();
        CHECK(eng.HandleChar(ch, &commit), L"字符被引擎消费");
    }
    PL(L"    编码=" + eng.code() + L" 候选=" + Join(eng.candidates()));
    CHECK(eng.code() == L"wqiy", L"编码累积为 wqiy");
    CHECK(eng.candidates().size() >= 2, L"四码多候时不自动上屏");
    CHECK(commit.empty(), L"没有误上屏");

    PL(L"[4] 退格");
    CHECK(eng.Backspace(), L"退格成功");
    CHECK(eng.code() == L"wqi", L"退格后编码为 wqi");
    eng.Reset();
    CHECK(eng.code().empty(), L"Reset 清空编码");

    PL(L"[5] 四码唯一自动上屏（显式关闭四码选单）");
    {
        snow::Config cfg = eng.config();
        const int oldMode = cfg.mode;
        cfg.mode = snow::kModeWubi;   // 四码唯一自动上屏是五笔模式专属行为
        cfg.fourCodeMenu = false;
        eng.SetConfig(cfg);
        c.clear();
        eng.lex().Query(L"aaan", &c);
        CHECK(c.size() == 1 && c[0].text == L"工艺", L"aaan 只有「工艺」一个候选");
        Type(eng, L"aaan", &commit);
        PL(L"    自动上屏=[" + commit + L"]");
        CHECK(commit == L"工艺", L"四码唯一自动上屏");
        CHECK(eng.code().empty(), L"上屏后编码已清空");
        cfg.fourCodeMenu = true;
        cfg.mode = oldMode;
        eng.SetConfig(cfg);
    }

    PL(L"[6] 用户造词与排序");
    eng.Reset();
    CHECK(eng.AddUserWord(L"鹏城信息", L"wqiy"), L"新增用户词");
    Type(eng, L"wqiy", &commit);
    PL(L"    wqiy -> " + Join(eng.candidates()));
    CHECK(!eng.candidates().empty() && eng.candidates()[0].text == L"鹏城信息",
          L"用户词排第一");
    CHECK(eng.candidates()[0].user, L"用户词标记正确");

    PL(L"[7] 锁定首选");
    std::wstring second;
    for (const auto& x : eng.candidates()) {
        if (x.text != L"鹏城信息") { second = x.text; break; }
    }
    CHECK(!second.empty(), L"取到第二候选");
    CHECK(eng.FixCandidate(second, L"wqiy"), L"锁定操作成功");
    Type(eng, L"wqiy", &commit);
    CHECK(!eng.candidates().empty() && eng.candidates()[0].text == second, L"锁定项排到第一");
    CHECK(eng.candidates()[0].fixedRank == 0, L"fixedRank 归零");
    CHECK(eng.ClearFix(second, L"wqiy"), L"取消锁定");
    Type(eng, L"wqiy", &commit);
    CHECK(eng.candidates()[0].text == L"鹏城信息", L"解锁后回到按权重排序");

    PL(L"[8] 持久化：重载后用户词还在");
    {
        snow::Engine eng2;
        CHECK(eng2.Init(lex, py, user, &err), L"第二次加载成功");
        Type(eng2, L"wqiy", &commit);
        CHECK(eng2.user().size() >= 1, L"用户词库非空");
        bool found = false;
        for (const auto& x : eng2.candidates())
            if (x.text == L"鹏城信息") found = true;
        CHECK(found, L"重载后仍能查到用户词");
    }

    PL(L"[9] 删除用户词");
    Type(eng, L"wqiy", &commit);
    for (const auto& x : eng.candidates()) {
        if (x.text == L"鹏城信息") { CHECK(eng.RemoveCandidate(x), L"删除用户词"); break; }
    }
    Type(eng, L"wqiy", &commit);
    bool still = false;
    for (const auto& x : eng.candidates())
        if (x.text == L"鹏城信息") still = true;
    CHECK(!still, L"删除后不再出现");

    PL(L"[10] 全角标点映射");
    {
        std::wstring p;
        CHECK(snow::MapFullWidthPunct(VK_OEM_COMMA, false, &p) && p == L"，", L"逗号 → ，");
        CHECK(snow::MapFullWidthPunct(VK_OEM_COMMA, true, &p) && p == L"《", L"Shift+逗号 → 《");
        CHECK(snow::MapFullWidthPunct(VK_OEM_PERIOD, false, &p) && p == L"。", L"句号 → 。");
        CHECK(snow::MapFullWidthPunct(VK_OEM_2, true, &p) && p == L"？", L"Shift+/ → ？");
        CHECK(snow::MapFullWidthPunct(0x31, true, &p) && p == L"！", L"Shift+1 → ！");
        CHECK(!snow::MapFullWidthPunct(0x30, false, &p), L"裸数字保持半角直通");
    }

    PL(L"[11] 候选分页");
    {
        eng.Reset();
        eng.setPageSize(1);
        Type(eng, L"wqiy", &commit);
        CHECK(eng.candidates().size() >= 2, L"至少两个候选");
        CHECK(eng.pageCount() == eng.candidates().size(), L"每页 1 个时候页数=候选数");
        const std::wstring first = eng.candidates()[0].text;
        CHECK(eng.TurnPage(1), L"翻到下一页");
        CHECK(eng.page() == 1 && eng.pageBegin() == 1, L"页码与起始位置同步");
        std::wstring picked;
        CHECK(eng.Select(0, &picked), L"按页内序号选词");
        CHECK(picked != first, L"选中的是第二页的词");
        eng.setPageSize(5);
    }

    PL(L"[12] 造词");
    {
        Type(eng, L"wqiy", &commit);
        CHECK(eng.AddPhraseSegment(0), L"第一段入缓冲");
        const std::wstring seg1 = eng.phraseText();
        CHECK(eng.phraseActive(), L"造词状态激活");
        commit.clear();
        for (wchar_t ch : std::wstring(L"aaan")) eng.HandleChar(ch, &commit, false);
        CHECK(commit.empty(), L"造词中不自动上屏");
        CHECK(eng.AddPhraseSegment(0), L"第二段入缓冲");
        CHECK(eng.phraseText() == seg1 + L"工艺", L"缓冲文字拼接正确");
        std::wstring text, pcode;
        bool saved = false;
        CHECK(eng.FinishPhrase(&text, &pcode, &saved), L"完成造词");
        PL(L"    合成词=" + text + L" 词码=" + pcode);
        CHECK(text == seg1 + L"工艺", L"合成词内容正确");
        CHECK(pcode.size() <= eng.maxCodeLen, L"词码不超过当前模式上限");
        CHECK(saved, L"已写入用户词库");
        Type(eng, L"wqiy", &commit);
        bool found = false;
        for (const auto& x : eng.candidates()) if (x.text == text) found = true;
        CHECK(found, L"新造词立刻可召回");
        eng.CancelPhrase();
        CHECK(!eng.phraseActive(), L"取消造词清空缓冲");
    }

    PL(L"[13] 多进程/多实例并发写词库");
    {
        const std::wstring shared = user + L".shared.tsv";
        DeleteFileW(shared.c_str());
        snow::Engine a, b;
        std::wstring e2;
        CHECK(a.Init(lex, py, shared, &e2), L"实例 A 初始化");
        CHECK(b.Init(lex, py, shared, &e2), L"实例 B 初始化");
        CHECK(a.AddUserWord(L"甲乙丙", L"wqiy"), L"A 写入一个词");
        CHECK(b.AddUserWord(L"丁戊己", L"wqiy"), L"B 写入另一个词");
        snow::Engine c3;
        CHECK(c3.Init(lex, py, shared, &e2), L"实例 C 重新加载");
        CHECK(c3.user().size() == 2, L"两个词都在，没有互相覆盖");
        DeleteFileW(shared.c_str());
    }

    // ================= v1.2 新增 =================
    PL(L"[14] 拼音词库：全拼 / 简拼 / z 字母");
    {
        std::vector<snow::Candidate> pyv;
        eng.pinyin().Query(L"ni", &pyv, 10);
        PL(L"    ni -> " + Join(pyv));
        CHECK(!pyv.empty() && pyv[0].text == L"你", L"全拼 ni 首选「你」");
        pyv.clear();
        eng.pinyin().Query(L"xywb", &pyv, 10);
        PL(L"    xywb -> " + Join(pyv));
        CHECK(!pyv.empty() && pyv[0].text == L"雪翼五笔", L"简拼 xywb 命中「雪翼五笔」");
        pyv.clear();
        eng.pinyin().Query(L"zhongguo", &pyv, 10);
        CHECK(!pyv.empty() && pyv[0].text == L"中国", L"全拼 zhongguo 首选「中国」");
        snow::Config wc = eng.config();
        wc.mode = snow::kModeWubi;
        CHECK(wc.codeChar(L'z') == false, L"五笔模式 z 不是编码字符");
        CHECK(eng.config().mode == snow::kModeMix && eng.config().codeChar(L'z'),
              L"默认混输模式 z 是合法编码");
    }

    PL(L"[15] 三种输入模式（独立干净词库，避免前面造词干扰）");
    {
        const std::wstring muser = user + L".mode.tsv";
        DeleteFileW(muser.c_str());
        snow::Engine m;
        CHECK(m.Init(lex, py, muser, &err), L"独立引擎初始化");
        snow::Config cfg;
        cfg.mode = snow::kModePinyin;
        m.SetConfig(cfg);
        CHECK(m.config().codeChar(L'z'), L"拼音模式允许 z");
        CHECK(m.maxCodeLen == 16, L"拼音模式编码上限 16");
        Type(m, L"zhongguo", &commit);
        PL(L"    拼音模式 -> " + Join(m.candidates()));
        CHECK(m.code() == L"zhongguo", L"拼音模式可输入 8 位编码");
        CHECK(!m.candidates().empty() && m.candidates()[0].text == L"中国",
              L"拼音模式首选「中国」");

        cfg.mode = snow::kModeMix;
        m.SetConfig(cfg);
        Type(m, L"wqiy", &commit);
        PL(L"    混输 wqiy -> " + Join(m.candidates()));
        CHECK(!m.candidates().empty() && m.candidates()[0].text == L"你",
              L"混输模式五笔候选仍优先");
        Type(m, L"piny", &commit);
        bool hasPinyin = false;
        for (const auto& x : m.candidates()) if (x.text == L"拼音") hasPinyin = true;
        CHECK(hasPinyin, L"混输模式拼音串也能召回「拼音」");

        cfg.mode = snow::kModeWubi;
        m.SetConfig(cfg);
        CHECK(m.maxCodeLen == 4, L"回到五笔模式编码上限 4");
        CHECK(!m.HandleChar(L'z', &commit), L"五笔模式拒绝 z");
        DeleteFileW(muser.c_str());
        DeleteFileW((muser + L".lock").c_str());
    }

    PL(L"[16] 五笔打不出单词 → 自动转拼音");
    {
        snow::Config cfg;
        cfg.mode = snow::kModeWubi;
        cfg.autoPinyin = true;
        eng.SetConfig(cfg);
        Type(eng, L"wubi", &commit);      // 五笔零候选，拼音前缀有「无比 / 无边…」
        PL(L"    wubi -> " + Join(eng.candidates()));
        CHECK(eng.autoPinyinActive(), L"触发自动转拼音提示位");
        CHECK(!eng.candidates().empty(), L"自动转拼音给出候选");
        bool has = false;
        for (const auto& x : eng.candidates()) if (x.text == L"无比") has = true;
        CHECK(has, L"转拼音后可召回「无比」");

        cfg.autoPinyin = false;
        eng.SetConfig(cfg);
        Type(eng, L"wubi", &commit);
        CHECK(eng.candidates().empty(), L"关闭开关后不再回退");
        CHECK(!eng.autoPinyinActive(), L"提示位复位");
        cfg.autoPinyin = true;
        eng.SetConfig(cfg);
    }

    PL(L"[17] 高频词自动前移升格");
    {
        const std::wstring fuser = user + L".freq.tsv";
        DeleteFileW(fuser.c_str());
        snow::Engine f;
        CHECK(f.Init(lex, py, fuser, &err), L"独立引擎初始化");
        snow::Config cfg;
        cfg.mode = snow::kModeWubi;
        cfg.freqAdjust = true;
        cfg.fourCodeMenu = true;
        f.SetConfig(cfg);

        Type(f, L"wqiy", &commit);
        CHECK(f.candidates().size() >= 2, L"wqiy 至少两个候选");
        const std::wstring target = f.candidates()[1].text;
        PL(L"    反复选中的词: " + target);
        for (int round = 0; round < 4; ++round) {
            Type(f, L"wqiy", &commit);
            size_t idx = f.pageLen();
            for (size_t k = 0; k < f.pageLen(); ++k) {
                if (f.candidates()[f.pageBegin() + k].text == target) { idx = k; break; }
            }
            if (idx < f.pageLen()) {
                std::wstring out;
                CHECK(f.Select(idx, &out), L"选中目标词");
            }
        }
        Type(f, L"wqiy", &commit);
        PL(L"    升格后 -> " + Join(f.candidates()));
        CHECK(!f.candidates().empty() && f.candidates()[0].text == target,
              L"高频词自动前移到首位");
        CHECK(f.user().freq_count() >= 1, L"词频记录已落盘");

        // 关掉开关后，词频不再影响排序
        cfg.freqAdjust = false;
        f.SetConfig(cfg);
        Type(f, L"wqiy", &commit);
        CHECK(!f.candidates().empty() && f.candidates()[0].text != target,
              L"关闭调频后回到默认词序");

        // 清空词频
        CHECK(f.user().ClearFreq(), L"清空调频记录");
        CHECK(f.user().freq_count() == 0, L"词频记录已清空");
        DeleteFileW(fuser.c_str());
        DeleteFileW((fuser + L".lock").c_str());
    }

    PL(L"[18] 四码弹出选单");
    {
        snow::Engine f;
        const std::wstring f2 = user + L".four.tsv";
        DeleteFileW(f2.c_str());
        CHECK(f.Init(lex, py, f2, &err), L"独立引擎初始化");
        snow::Config cfg;
        cfg.mode = snow::kModeWubi;
        cfg.fourCodeMenu = true;
        f.SetConfig(cfg);
        Type(f, L"aaan", &commit);
        CHECK(commit.empty(), L"开启四码选单时不自动上屏");
        CHECK(f.fourCodeMenuActive(), L"四码选单状态激活");
        CHECK(!f.candidates().empty(), L"候选保留供选词 / 右键管理");
        cfg.fourCodeMenu = false;
        f.SetConfig(cfg);
        Type(f, L"aaan", &commit);
        CHECK(commit == L"工艺", L"关闭四码选单后恢复四码唯一自动上屏");
        DeleteFileW(f2.c_str());
        DeleteFileW((f2 + L".lock").c_str());
    }

    PL(L"[19] 半角标点 / 全角字母数字映射");
    {
        std::wstring p;
        CHECK(snow::MapHalfWidthPunct(VK_OEM_COMMA, false, &p) && p == L",", L"逗号 → ,");
        CHECK(snow::MapHalfWidthPunct(VK_OEM_PERIOD, false, &p) && p == L".", L"句号 → .");
        CHECK(snow::MapHalfWidthPunct(VK_OEM_1, true, &p) && p == L":", L"Shift+分号 → :");
        CHECK(!snow::MapHalfWidthPunct(0x30, false, &p), L"裸数字不参与标点映射");
        CHECK(snow::MapFullShapeChar(L'A', &p) && p == L"Ａ", L"A → 全角 Ａ");
        CHECK(snow::MapFullShapeChar(L'7', &p) && p == L"７", L"7 → 全角 ７");
        CHECK(snow::MapFullShapeChar(L' ', &p) && p == L"　", L"空格 → 全角空格");
        CHECK(!snow::MapFullShapeChar(L'，', &p), L"非 ASCII 字符不做全角映射");
    }

    PL(L"[20] 统一配置层：默认值 / 跨实例同步 / 边界钳制");
    {
        const std::wstring dir = L"D:\\SnowWubi\\IME\\build\\cfgtest";
        CreateDirectoryW(dir.c_str(), nullptr);
        const std::wstring cfgPath = dir + L"\\engine_state.json";
        DeleteFileW(cfgPath.c_str());

        snow::ConfigFile a;
        a.Init(dir);
        const snow::Config& d = a.Get();
        CHECK(d.mode == snow::kModeMix, L"默认模式是五笔+拼音（v1.3）");
        CHECK(d.pageSize == 5, L"默认每页 5 个候选");
        CHECK(d.shiftMode == snow::kShiftLeft, L"默认左 Shift 切换输入模式");
        CHECK(d.fourCodeMenu && d.freqAdjust && d.autoPinyin, L"三个新开关默认开启");
        bool allOff = true;
        for (int i = 0; i < snow::kHkCount; ++i) if (d.hotkeys[i] != 0) allOff = false;
        CHECK(allOff, L"默认不启用任何自定义快捷键（不占用 Ctrl+C/V）");

        a.Modify([](snow::Config& c) {
            c.mode = snow::kModeMix;
            c.fullpunct = false;
            c.pageSize = 8;
            c.hotkeys[snow::kHkMode] = 1;
        });
        snow::ConfigFile b;
        b.Init(dir);
        const snow::Config& e = b.Get();
        CHECK(e.mode == snow::kModeMix, L"跨实例读到新输入模式");
        CHECK(e.fullpunct == false, L"跨实例读到半角标点");
        CHECK(e.pageSize == 8, L"跨实例读到每页候选数");
        CHECK(e.hotkeys[snow::kHkMode] == 1, L"跨实例读到自定义快捷键");

        // 写一份含非法值的 JSON，验证解析时钳制到合法范围
        HANDLE hf = CreateFileW(cfgPath.c_str(), GENERIC_WRITE, 0, nullptr,
                                CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hf != INVALID_HANDLE_VALUE) {
            const char* bad = "{\"mode\": 99, \"page_size\": 999, \"shift_mode\": -3}";
            DWORD w = 0;
            WriteFile(hf, bad, (DWORD)strlen(bad), &w, nullptr);
            CloseHandle(hf);
        }
        snow::ConfigFile c4;
        c4.Init(dir);
        CHECK(c4.Get().mode == snow::kModeMix, L"非法 mode 被钳制");
        CHECK(c4.Get().pageSize == 9, L"非法 pageSize 被钳制到 9");
        CHECK(c4.Get().shiftMode == 0, L"非法 shiftMode 被钳制到 0");
        DeleteFileW(cfgPath.c_str());
        RemoveDirectoryW(dir.c_str());
    }

    // ================= v1.3 新增 =================
    PL(L"[21] 混输短码只出五笔，四码起放行拼音");
    {
        const std::wstring su = user + L".mixshort.tsv";
        DeleteFileW(su.c_str());
        snow::Engine m;
        CHECK(m.Init(lex, py, su, &err), L"混输测试引擎初始化");
        snow::Config c;
        c.mode = snow::kModeMix;
        m.SetConfig(c);

        Type(m, L"ni", &commit);
        bool onlyWubi = !m.candidates().empty();
        for (const auto& x : m.candidates()) {
            if (x.source != snow::kSrcWubi) onlyWubi = false;
        }
        PL(L"    混输 ni -> " + Join(m.candidates()));
        CHECK(onlyWubi, L"混输 1–3 码只显示五笔候选");

        Type(m, L"bagu", &commit);
        bool hasPy = false;
        for (const auto& x : m.candidates()) {
            if (x.source == snow::kSrcPinyin) hasPy = true;
        }
        PL(L"    混输 bagu -> " + Join(m.candidates()));
        CHECK(hasPy, L"混输四码起拼音候选参与");
        DeleteFileW(su.c_str());
    }

    PL(L"[22] 混输硬优先级：五笔候选排在拼音候选之前");
    {
        const std::wstring pu = user + L".prio.tsv";
        DeleteFileW(pu.c_str());
        snow::Engine m;
        CHECK(m.Init(lex, py, pu, &err), L"优先级测试引擎初始化");
        snow::Config c;
        c.mode = snow::kModeMix;
        m.SetConfig(c);
        Type(m, L"bagu", &commit);
        size_t firstWubi = m.candidates().size(), firstPy = m.candidates().size();
        for (size_t i = 0; i < m.candidates().size(); ++i) {
            if (firstWubi == m.candidates().size() &&
                m.candidates()[i].source == snow::kSrcWubi) firstWubi = i;
            if (firstPy == m.candidates().size() &&
                m.candidates()[i].source == snow::kSrcPinyin) firstPy = i;
        }
        PL(L"    bagu 首选五笔位置=" + std::to_wstring(firstWubi) +
           L" 首选拼音位置=" + std::to_wstring(firstPy));
        CHECK(firstWubi < firstPy, L"五笔候选优先于拼音候选");
        DeleteFileW(pu.c_str());
    }

    PL(L"[23] 反向编码标注：五笔码 / 拼音码互查");
    {
        const std::wstring w = eng.WubiFor(L"中国");
        const std::wstring p = eng.PinyinFor(L"中国");
        PL(L"    中国 -> 五笔[" + w + L"] 拼音[" + p + L"]");
        CHECK(!w.empty() && w.size() <= 4, L"五笔反查非空且不超过四码");
        CHECK(p == L"zhongguo", L"拼音反查「中国」得到 zhongguo");
    }

    PL(L"[24] 编入新词自动生成五笔编码并高频置顶");
    {
        const std::wstring nu = user + L".newword.tsv";
        DeleteFileW(nu.c_str());
        snow::Engine n;
        CHECK(n.Init(lex, py, nu, &err), L"新词测试引擎初始化");
        CHECK(n.AddUserWord(L"鹏城科技", L""), L"编码留空时成功编入");
        std::vector<snow::UserWord> uw;
        n.user().ListAll(&uw);
        CHECK(uw.size() == 1 && !uw[0].code.empty(), L"自动生成了五笔编码");
        bool asciiCode = !uw[0].code.empty();
        for (wchar_t ch : uw[0].code) {
            if (ch < L'a' || ch > L'y') asciiCode = false;
        }
        PL(L"    鹏城科技 -> 自动编码[" + (uw.empty() ? L"" : uw[0].code) + L"]");
        CHECK(asciiCode && uw[0].code.size() <= 4, L"自动编码为 1–4 位 a-y");

        snow::Config c;
        c.mode = snow::kModeMix;
        n.SetConfig(c);
        Type(n, uw[0].code, &commit);
        CHECK(!n.candidates().empty() && n.candidates()[0].text == L"鹏城科技",
              L"新编入的词排在同码首位");
        HANDLE f = CreateFileW(nu.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        std::string raw;
        if (f != INVALID_HANDLE_VALUE) {
            char buf[4096]{};
            DWORD rd = 0;
            ReadFile(f, buf, sizeof(buf) - 1, &rd, nullptr);
            CloseHandle(f);
            raw.assign(buf, rd);
        }
        CHECK(raw.find("f\t") != std::string::npos, L"新词同时写入高频词频行");
        DeleteFileW(nu.c_str());
    }

    PL(L"[25] 左 Shift 模式循环顺序与两键快捷键预设");
    {
        CHECK(snow::NextMode(snow::kModeMix) == snow::kModePinyin, L"混输 → 拼音");
        CHECK(snow::NextMode(snow::kModePinyin) == snow::kModeWubi, L"拼音 → 五笔");
        CHECK(snow::NextMode(snow::kModeWubi) == snow::kModeMix, L"五笔 → 混输");
        bool twoKey = true;
        for (int i = 1; i < snow::kHotkeyPresetCount; ++i) {
            const snow::HotkeyPreset& hp = snow::kHotkeyPresets[i];
            const unsigned mods = hp.mods;
            const int bits = ((mods & MOD_CONTROL) ? 1 : 0) +
                             ((mods & MOD_ALT) ? 1 : 0) +
                             ((mods & MOD_SHIFT) ? 1 : 0);
            if (bits != 1) twoKey = false;
            if (hp.vk >= 'A' && hp.vk <= 'Z') twoKey = false;   // 不占用 Ctrl+字母
        }
        CHECK(twoKey, L"所有启用预设均为单个修饰键 + 标点键");
    }

    PL(L"[26] 旧版配置一次性迁移到默认混输");
    {
        const std::wstring dir = L"D:\\SnowWubi\\IME\\build\\cfgtest2";
        CreateDirectoryW(dir.c_str(), nullptr);
        const std::wstring cp = dir + L"\\engine_state.json";
        HANDLE hf = CreateFileW(cp.c_str(), GENERIC_WRITE, 0, nullptr,
                                CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hf != INVALID_HANDLE_VALUE) {
            const char* oldCfg = "{\"chinese\":1,\"mode\":0,\"version\":\"1.2.0\"}";
            DWORD wr = 0;
            WriteFile(hf, oldCfg, (DWORD)strlen(oldCfg), &wr, nullptr);
            CloseHandle(hf);
        }
        snow::ConfigFile old;
        old.Init(dir);
        CHECK(old.Get().mode == snow::kModeMix, L"v1.2 配置迁移到混输默认");
        old.Modify([](snow::Config&) {});

        HANDLE hf2 = CreateFileW(cp.c_str(), GENERIC_WRITE, 0, nullptr,
                                 CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hf2 != INVALID_HANDLE_VALUE) {
            const char* newCfg = "{\"chinese\":1,\"mode\":0,\"version\":\"1.3.0\"}";
            DWORD wr = 0;
            WriteFile(hf2, newCfg, (DWORD)strlen(newCfg), &wr, nullptr);
            CloseHandle(hf2);
        }
        snow::ConfigFile cur;
        cur.Init(dir);
        CHECK(cur.Get().mode == snow::kModeWubi, L"v1.3 用户主动选的五笔不再被迁移覆盖");
        DeleteFileW(cp.c_str());
        RemoveDirectoryW(dir.c_str());
    }

    PL(L"");
    PL(L"通过 " + std::to_wstring(g_pass) + L" 项，失败 " + std::to_wstring(g_fail) + L" 项");
    return g_fail == 0 ? 0 : 1;
}
