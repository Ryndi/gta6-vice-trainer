#include <windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

using Any = uintptr_t;
struct Entity {
    uint64_t a = 0, b = 0;
    bool valid() const { return a != 0 || b != 0; }
    bool operator==(const Entity& o) const { return a == o.a && b == o.b; }
    bool operator!=(const Entity& o) const { return !(*this == o); }
};
using Ped = Entity;
struct Vector3 { float x = 0, y = 0, z = 0, _w = 0; };

static uint64_t last_requested_model = 0;
static uint64_t last_checked_loaded = 0;
static uint64_t last_released_model = 0;
static bool model_loaded_state = false;

bool nativeExists(uint64_t) { return true; }

namespace vh {
template<typename R, typename... Args>
R invoke(uint64_t hash, Args... args) {
    if constexpr (sizeof...(Args) >= 1) {
        auto first_as_u64 = [](auto first, auto...) -> uint64_t {
            if constexpr (std::is_same_v<decltype(first), uint64_t>) return first;
            else return 0;
        };
        const uint64_t m = first_as_u64(args...);
        if (hash == 0x9DB903CF05D701C5ull) last_requested_model = m;
        if (hash == 0x622A2E49ED7C4747ull) last_checked_loaded = m;
        if (hash == 0xD742B065B5269106ull) last_released_model = m;
    }
    if constexpr (std::is_same_v<R, void>) {
        return;
    } else if constexpr (std::is_same_v<R, BOOL>) {
        if (hash == 0x622A2E49ED7C4747ull) return model_loaded_state ? TRUE : FALSE;
        if (hash == 0xF848F103C6D37271ull || hash == 0xD21824F5CAB09D98ull) return TRUE;
        return FALSE;
    } else {
        return R{};
    }
}
} // namespace vh

namespace vehicle_access {
constexpr uintptr_t guid_offset = 0x2A6520;
struct LockState { uint32_t doors = 1, engine = 0; };
struct Pool {
    uintptr_t storage;
    uint32_t stride, capacity, used, reserved;
    uintptr_t pages;
    uint64_t free_head;
    uintptr_t slots;
    uint32_t required_flags, padding;
};
constexpr bool slot_is_live(uint32_t state, uint32_t required) { return (state & required) == required; }
uintptr_t base() { return 0; }
template<class T> bool read(uintptr_t, T&) { return false; }
bool copy(uintptr_t, void*, size_t) { return false; }
bool signature(uintptr_t, const std::array<uint8_t, 12>&) { return false; }
bool resolver_available() { return false; }
Entity guid(uintptr_t) { return {}; }
bool nearest(Vector3, Entity, Entity&) { return false; }
bool read_lock(Entity, LockState&) { return false; }
bool unlocked(const LockState&) { return true; }
bool unlock(Entity) { return true; }
int read_tracker(Entity, uint32_t&, uint32_t&) { return -10; }
} // namespace vehicle_access

#include "../vice-reference/src/vehicle_spawn.inc"

#define require(cond) do { if (!(cond)) { std::fprintf(stderr, "FAILED line %d: %s\n", __LINE__, #cond); return 1; } } while (0)

int main() {
    using namespace vehicle_spawn;
    require(sizeof(Request) == 0xC0);
    require(offsetof(Request, position) == 0x20);
    require(offsetof(Request, mods) == 0x68);
    require(offsetof(Request, extra_tuning) == 0xB8);

    const int all_count = control(1, 0, 0);
    const int static_count = static_cast<int>(sizeof(kStaticCatalog) / sizeof(kStaticCatalog[0]));
    require(static_count >= 300);
    require(all_count == 1 + static_count);
    require(control(5, 0, 0) == kCategoryCount);

    char display[128]{};
    char internal[64]{};
    uint64_t model = 0;
    require(info_for(-1, 0, nullptr, display, sizeof(display), nullptr, 0));
    require(std::string(display) == "Tümü");
    require(info_for(-1, 1, nullptr, display, sizeof(display), nullptr, 0));
    require(std::string(display) == "Süper");

    require(info_for(0, 0, &model, display, sizeof(display), internal, sizeof(internal)));
    require(model == 0 && std::string(internal) == "clone");

    // Verify 64-bit model key preservation (both high and low 32-bit halves).
    require(info_for(0, 1, &model, display, sizeof(display), internal, sizeof(internal)));
    require(model == kStaticCatalog[0].model);
    require((model >> 32) != 0);

    // Every category sum equals static_count.
    int cat_sum = 0;
    for (int c = 1; c < kCategoryCount; ++c) {
        cat_sum += control(1, c, 0);
    }
    require(cat_sum == static_count);

    // 64-bit key reaches native invoke without 32-bit truncation.
    const uint64_t sample_key = 0x4A107770FE63D53AULL;
    vh::invoke<void>(kRequestModel, sample_key, BOOL{TRUE});
    require(last_requested_model == sample_key);
    model_loaded_state = true;
    require(vh::invoke<BOOL>(kHasModelLoaded, sample_key) == TRUE);
    require(last_checked_loaded == sample_key);
    vh::invoke<void>(kSetModelAsNoLongerNeeded, sample_key);
    require(last_released_model == sample_key);

    // Model max speed cache + live stats readback.
    int out_kmh = 0, out_body = 0;
    require(live_stats(&out_kmh, &out_body) == 0);
    record_model_speed(kStaticCatalog[0].model, 218);
    require(control(7, 0, 1) == 218);

    std::printf("Vehicle spawn tests passed (%d static models across %d categories)\n",
        static_count, kCategoryCount);
    return 0;
}
