#include <windows.h>
#include <victory_mod_sdk.h>

namespace {
using Value = int (*)(int);
Value original = nullptr;

__declspec(noinline) int value(int number) { return number * 7 + 2; }
int detour(int number) { return original(number) + 100; }

bool mode(const wchar_t* expected) {
    wchar_t selected[24]{};
    return GetEnvironmentVariableW(L"VICE_TRAINER_TEST_MODE", selected, 24) != 0 &&
        lstrcmpW(selected, expected) == 0;
}

void VICTORY_MOD_CALL load(const victory_mod_host_api* host) {
    if (mode(L"hook") &&
        !host->install_hook(reinterpret_cast<void*>(value), reinterpret_cast<void*>(detour),
            reinterpret_cast<void**>(&original))) {
        RaiseException(0xE0000001, EXCEPTION_NONCONTINUABLE, 0, nullptr);
    }
    if (mode(L"fault")) RaiseException(0xE0000001, EXCEPTION_NONCONTINUABLE, 0, nullptr);
}

void VICTORY_MOD_CALL unload() {}

const victory_mod_descriptor descriptor{
    sizeof(victory_mod_descriptor), VICTORY_MOD_SDK_ABI_VERSION,
    "Reload fixture", "test", load, nullptr, unload
};
}

extern "C" __declspec(dllexport) const victory_mod_descriptor* VICTORY_MOD_CALL victory_mod_query() {
    return mode(L"invalid") ? nullptr : &descriptor;
}

extern "C" __declspec(dllexport) int fixtureValue(int number) { return value(number); }
