#include <cstdio>
#include <string>

#include "runner.h"

static int run(const std::string& self) {
    std::string out = "test-results.txt";
    size_t k = self.find_last_of("\\/");
    if (k != std::string::npos) out = self.substr(0, k + 1) + out;
    sctest::g_log = std::fopen(out.c_str(), "w");
    for (auto& [name, fn] : sctest::registry()) {
        int before = sctest::g_fail;
        fn();
        sctest::logf("%s %s\n", sctest::g_fail == before ? "ok  " : "FAIL", name);
    }
    sctest::logf("%d checks, %d failed\n", sctest::g_checks, sctest::g_fail);
    if (sctest::g_log) std::fclose(sctest::g_log);
    return sctest::g_fail ? 1 : 0;
}

#ifdef _WIN32
#include <windows.h>
// the whole project links with -municode (ADR-0018), so the console entry point is wmain
int wmain(int, wchar_t**) {
    char buf[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    return run(buf);
}
#else
int main(int argc, char** argv) { return run(argc > 0 && argv[0] ? argv[0] : ""); }
#endif
