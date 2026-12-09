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
struct ModItems {
    uint64_t header[2]{};
    uint64_t count{2};
    uint64_t unused[2]{};
    uint32_t parts[2]{20, 10};
};
static ModItems fitted_parts;
static uint32_t requested_preset = 0;
static int preset_call_count = 0;

bool nativeExists(uint64_t) { return true; }

namespace vh {
template<typename R, typename... Args>
R invoke(uint64_t hash, Args... args) {
    if constexpr (sizeof...(Args) == 2) {
        const auto handle_preset_native = [&](auto, auto value) {
            if constexpr (std::is_same_v<decltype(value), Any>) {
                if (hash == 0xA94B764BC661FD57ull) {
                    *reinterpret_cast<uintptr_t*>(value) = reinterpret_cast<uintptr_t>(&fitted_parts);
                }
            }
            if constexpr (std::is_same_v<decltype(value), uint32_t>) {
                if (hash == 0x6641A3E95C5A9BCFull) {
                    requested_preset = value;
                    ++preset_call_count;
                }
            }
        };
        handle_preset_native(args...);
    }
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
        if (hash == 0xD1F0E9882BD42914ull) return TRUE;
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
bool copy(uintptr_t address, void* out, size_t size) {
    const uintptr_t begin = reinterpret_cast<uintptr_t>(&fitted_parts);
    if (address < begin || address - begin >= sizeof(fitted_parts) ||
        size > sizeof(fitted_parts) - (address - begin)) return false;
    std::memcpy(out, reinterpret_cast<const void*>(address), size);
    return true;
}
template<class T> bool read(uintptr_t address, T& out) { return copy(address, &out, sizeof(out)); }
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

    constexpr uint64_t hellfire_model = 0x1E4C5B339626C217ull;
    constexpr uint32_t devils_rope_preset = 0x9BA7D70Cu;
    for (const int category : {0, 4}) {
        int matches = 0;
        for (int index = 0; index < count_for_category(category); ++index) {
            uint32_t preset = 0;
            require(info_for(category, index, &model, display, sizeof(display),
                internal, sizeof(internal), &preset));
            if (model != hellfire_model) continue;
            ++matches;
            if (std::string(internal) == "gauntlet4") {
                require(preset == 0);
            } else {
                require(std::string(display) == "Bravado Devil's Rope Gauntlet");
                require(preset == devils_rope_preset);
            }
        }
        require(matches == 2);
    }

    const Ped ped{1, 0};
    g_work.active = true;
    g_work.submitted = true;
    g_work.ped = ped;
    g_work.result_vehicle = Entity{2, 0};
    g_work.started_at = GetTickCount64();
    g_work.appearance_preset = devils_rope_preset;
    g_work.enter_vehicle = false;
    tick(ped);
    require(requested_preset == devils_rope_preset && preset_call_count == 1);
    require(!g_work.postprocess_started);

    std::swap(fitted_parts.parts[0], fitted_parts.parts[1]);
    g_work.next_poll_at = 0;
    tick(ped);
    require(!g_work.postprocess_started && preset_call_count == 1);

    const WorkState awaiting_preset = g_work;
    g_work.next_poll_at = 0;
    g_work.preset_started_at -= 2000;
    tick(ped);
    require(control(3, 0, 0) == StatusPresetUnconfirmed && preset_call_count == 1);

    g_work = awaiting_preset;
    fitted_parts.parts[1] = 30;
    g_work.next_poll_at = 0;
    tick(ped);
    require(g_work.postprocess_started && preset_call_count == 1);
    release();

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
