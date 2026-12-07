#include "update_runner.h"
#include <cstdio>
#include <vector>

namespace {
struct Notice {
    update_feed::Event event;
    bool manual;
};

std::vector<Notice> notices;
bool unexpected_exit = false;

bool manual_check_joins_automatic(const std::filesystem::path& root, bool writes_result) {
    std::filesystem::create_directories(root);
    if (writes_result) std::ofstream(root / L"report-current").put('\n');
    notices.clear();
    unexpected_exit = false;
    update_runner::Runner runner;
    runner.configure(root / L"gta6-mod-sdk", GetModuleHandleW(nullptr));
    runner.start(false);
    runner.start(true);

    const auto deadline = GetTickCount64() + 10000;
    while (GetTickCount64() < deadline && notices.empty() && !unexpected_exit) {
        runner.tick();
        Sleep(20);
    }
    const char* expected_phase = writes_result ? "current" : "failed";
    const bool passed = notices.size() == 1 && notices.front().manual &&
        notices.front().event.phase == expected_phase && unexpected_exit == !writes_result;
    std::printf("%s manual request received %s from the active check\n", passed ? "PASS" : "FAIL", expected_phase);
    return passed;
}
}

void host::log(victory_mod_log_level, const char*) { unexpected_exit = true; }

void menu::show_update(const update_feed::Event& event, bool manual) {
    notices.push_back({event, manual});
}

int main() {
    const auto root = std::filesystem::temp_directory_path() /
        (L"vice-update-runner-" + std::to_wstring(GetCurrentProcessId()));
    const bool current = manual_check_joins_automatic(root / L"current", true);
    const bool failed = manual_check_joins_automatic(root / L"failure", false);
    std::filesystem::remove_all(root);
    return current && failed ? 0 : 1;
}
