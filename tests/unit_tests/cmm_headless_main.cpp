// 文件用途：无头渲染的独立入口 —— 只跑参考光栅器、图层解析与设置页探针，并把页面导出为 PNG；
// 因此不必等整套单元测试就能比较改动前后的图像。
// File purpose: the standalone entry point of the headless renderer — it runs only the reference rasterizer,
// the layer resolution and the settings-page probes, and dumps a page to a PNG, so images can be compared
// without waiting for the whole unit-test suite.
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>

// 由测试翻译单元导出：汇总断言与命令行导出。
// Exported by the test translation unit: the aggregate assertions and the command-line dump.
int TestHeadlessRender();
int RunHeadlessPageDump(int argc, char** argv);

int main(int argc, char** argv) {
    // 单测进程不叫游戏名，宿主入口默认会拒绝初始化；这里显式放行，与测试主程序一致。
    // The test process is not the game, so the host entry refuses by default; allow it explicitly, matching the
    // unit-test main program.
    SetEnvironmentVariableW(L"CMM_ALLOW_NON_GAME_PROCESS", L"1");
    // 有 --dump-page 时只导出页面；否则跑无头断言。
    // With --dump-page only the page is dumped; otherwise the headless assertions run.
    const int dumped = RunHeadlessPageDump(argc, argv);
    if (dumped >= 0) return dumped;
    if (TestHeadlessRender() != 0) return 1;
    // 没有请求导出时，顺带把三个页面写到当前目录，方便人工看基线。
    // When no dump was requested, also write all three pages into the working directory for a visual baseline.
    for (const char* page : {"list", "settings", "visuals"}) {
        const char* arguments[] = {"cmm_headless_dump", "--dump-page", page, "--size", "1920x1200"};
        const std::string out = std::string("headless_") + page + ".png";
        const char* withOut[] = {"cmm_headless_dump", "--dump-page", page, "--size", "1920x1200", "--out",
                                 out.c_str()};
        (void)arguments;
        RunHeadlessPageDump(static_cast<int>(sizeof(withOut) / sizeof(withOut[0])),
                            const_cast<char**>(withOut));
    }
    std::printf("All headless renderer checks passed.\n");
    return 0;
}
