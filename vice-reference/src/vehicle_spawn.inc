// Async vehicle spawner for Scarlett 1.0.2.1 (6AF783D4), running on the PlayerVitals script fiber.
// Uses 64-bit model keys, model/collision streaming, the internal async create request (+0x04ABE250),
// vehicle pool slot diffing (+0x0ABBE8C8) + GUID resolution (+0x002A6520), and automatic unlock,
// tracker removal, ground/water placement, and optional driver-seat warp.
namespace vehicle_spawn {

struct Preset {
    uint64_t model;
    const char* internal_name;
    const char* display_name;
    uint8_t category;
    uint32_t appearance_preset{};
};

constexpr Preset kStaticCatalog[] = {
#include "vehicle_catalog.inc"
};

constexpr const char* kCategoryNames[] = {
    "Tümü",
    "Süper",
    "Spor",
    "Klasik Spor",
    "Kaslı",
    "Coupe",
    "Sedan",
    "Kompakt",
    "SUV",
    "Pickup",
    "Arazi",
    "Van",
    "Motosiklet",
    "Bisiklet",
    "Tekne",
    "Helikopter",
    "Uçak",
    "Acil Durum",
    "Askeri",
    "Kamyon",
    "Servis",
    "Endüstriyel",
    "Hizmet",
    "Römork",
    "Tren",
    "Diğer",
};
constexpr int kCategoryCount = static_cast<int>(sizeof(kCategoryNames) / sizeof(kCategoryNames[0]));

// Scarlett 1.0.2.1 RVAs and native hashes.
constexpr uintptr_t kSubmitRva = 0x04ABE250;
constexpr uintptr_t kModelCatalogRva = 0x0A922F30;
constexpr uintptr_t kModelStorageRva = 0x0AB83EC0;
constexpr uintptr_t kLookupLabelRva = 0x010FBF80;

constexpr uint64_t kCurrentVehicle = 0xE5D157829F6B52FEull;
constexpr uint64_t kSetPedIntoVehicle = 0xEE3A097B6582F6EBull;
constexpr uint64_t kCoordinates = 0x6C660BB25792A0F9ull;
constexpr uint64_t kHeading = 0x91D0AAF83DCF226Aull;
constexpr uint64_t kEntityModel = 0x6DEF2C9A2589560Cull;
constexpr uint64_t kDoesEntityExist = 0xD1F0E9882BD42914ull;
constexpr uint64_t kIsModelValid = 0xF848F103C6D37271ull;
constexpr uint64_t kIsModelVehicle = 0xD21824F5CAB09D98ull;
constexpr uint64_t kIsModelBoat = 0xA48BC4EA86630383ull;
constexpr uint64_t kModelDisplayName = 0x18E48FD30685E9FAull;
constexpr uint64_t kRequestModel = 0x9DB903CF05D701C5ull;
constexpr uint64_t kHasModelLoaded = 0x622A2E49ED7C4747ull;
constexpr uint64_t kSetModelAsNoLongerNeeded = 0xD742B065B5269106ull;
constexpr uint64_t kRequestCollisionAtCoord = 0xAF2E76B07C5728E9ull;
constexpr uint64_t kGetGroundZ = 0x9CE61954D5D63565ull;
constexpr uint64_t kGetWaterHeight = 0xD77EC09603574DC0ull;
constexpr uint64_t kSetVehicleOnGround = 0xFE1F80AD8D9CCCDAull;
constexpr uint64_t kRemoveVehicleMod = 0xBAF45734DD937C4Eull;
constexpr uint64_t kGetVehicleEstimatedMaxSpeed = 0x6EAD60F401AD0CBBull;
constexpr uint64_t kGetVehicleBodyHealth = 0x81CC3E91BDEEC47Aull;
// Kerosene's Scarlett 1.0.2.1 vehicle preset tests document this native pair.
constexpr uint64_t kApplyVehiclePreset = 0x6641A3E95C5A9BCFull;
constexpr uint64_t kGetVehicleModItems = 0xA94B764BC661FD57ull;

enum StatusCode : int {
    StatusPending = 0,
    StatusSpawned = 1,
    StatusSpawnedAndSeated = 2,
    StatusPartial = -7,
    StatusNotReady = -1,
    StatusNoCloneSource = -2,
    StatusInvalidModel = -3,
    StatusLoadTimeout = -4,
    StatusRejected = -5,
    StatusPoolTimeout = -6,
    StatusPresetUnavailable = -8,
    StatusPresetUnconfirmed = -9,
};

struct alignas(16) Request {
    uint64_t model{};
    uint32_t random_type{}, reserved0{};
    void* variation{};
    uint32_t variation_hash{};
    int32_t region{-1};
    Vector3 position{}; // +0x20
    float heading{}, ground_offset{};
    uint8_t flags[0x18]{}; // +0x38 .. +0x4F
    float tuning{}, placement_radius{3.0f};
    uint64_t reserved1{};
    uint32_t mod_capacity{9}, mod_count{};
    uint32_t* mods{}; // +0x68
    uint32_t inline_mods[9]{};
    uint32_t reserved2[3]{};
    Vector3 rotation{}; // +0xA0
    uint32_t script_hash{};
    int32_t source_index{-1};
    float extra_tuning{};
    uint32_t reserved3{};
};
static_assert(sizeof(Request) == 0xC0);
static_assert(offsetof(Request, position) == 0x20);
static_assert(offsetof(Request, flags) == 0x38);
static_assert(offsetof(Request, mods) == 0x68);
static_assert(offsetof(Request, inline_mods) == 0x70);
static_assert(offsetof(Request, rotation) == 0xA0);
static_assert(offsetof(Request, extra_tuning) == 0xB8);

struct RuntimeEntry {
    uint64_t model{};
    std::string internal_name;
    std::string display_name;
};

struct QueuedRequest {
    bool pending{false};
    bool clone_current{false};
    bool enter_vehicle{true};
    uint64_t model{0};
    uint32_t appearance_preset{};
};

struct WorkState {
    bool active{false};
    bool is_boat{false};
    bool submitted{false};
    bool postprocess_started{false};
    bool enter_vehicle{true};
    bool unlock_requested{false};
    bool tracker_checked{false};
    bool tracker_removed{false};
    bool seat_warped{false};
    bool seat_retried{false};
    bool ground_applied{false};
    Ped ped{};
    uint64_t model{0};
    uint32_t appearance_preset{};
    ULONGLONG preset_started_at{};
    std::vector<uint32_t> original_mod_items;
    Vector3 target{};
    float heading{0.0f};
    uint32_t request_id{0};
    ULONGLONG started_at{0};
    ULONGLONG submitted_at{0};
    ULONGLONG next_poll_at{0};
    ULONGLONG post_started_at{0};
    Entity result_vehicle{};
    vehicle_access::Pool pool{};
    std::vector<uint32_t> before_slots;
};

std::mutex g_mutex;
QueuedRequest g_queued{};
WorkState g_work{};
std::atomic<int> g_terminal_status{0};
std::atomic<bool> g_busy{false};
std::atomic<bool> g_live_valid{false};
std::atomic<int> g_live_max_speed_kmh{0};
std::atomic<int> g_live_body_pct{0};
std::vector<std::pair<uint64_t, int>> g_model_max_speeds;
ULONGLONG g_last_stats_sample{0};

std::vector<RuntimeEntry> g_runtime_models;
std::vector<uint64_t> g_known_models;
bool g_known_initialized{false};
struct RuntimeScanState {
    uintptr_t catalog{};
    uintptr_t storage{};
    uintptr_t offsets{};
    uint32_t count{};
    uint32_t next_index{};
    ULONGLONG next_batch_at{};
    bool started{false};
    bool active{false};
} g_scan{};

bool is_finite_vec(const Vector3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool executable_rva(uintptr_t rva) {
    const auto base = vehicle_access::base();
    if (!base) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(reinterpret_cast<const void*>(base + rva), &mbi, sizeof(mbi))) return false;
    return mbi.State == MEM_COMMIT &&
           mbi.AllocationBase == reinterpret_cast<const void*>(base) &&
           !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
           (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
}

bool read_pool(vehicle_access::Pool& out) {
    uintptr_t addr = 0;
    const auto base = vehicle_access::base();
    if (!base || !vehicle_access::read(base + 0x0ABBE8C8, addr) || !vehicle_access::read(addr, out)) {
        return false;
    }
    return out.storage && out.slots && out.stride == 0x100 &&
           out.capacity > 0 && out.capacity <= 16384 && out.required_flags == 0x1FFFF &&
           out.storage <= UINTPTR_MAX - static_cast<uintptr_t>(out.capacity) * out.stride &&
           out.slots <= UINTPTR_MAX - static_cast<uintptr_t>(out.capacity) * sizeof(uint32_t);
}

bool read_pool_slots(const vehicle_access::Pool& pool, std::vector<uint32_t>& out) {
    out.resize(pool.capacity);
    return vehicle_access::copy(pool.slots, out.data(), out.size() * sizeof(uint32_t));
}

uint32_t guarded_submit(uintptr_t submit_addr, Request* req, int* status_out) {
    alignas(16) std::array<uintptr_t, 12> callbacks{};
    __try {
        return reinterpret_cast<uint32_t(__fastcall*)(Request*, const void*, int*)>(submit_addr)(
            req, callbacks.data(), status_out);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *status_out = -1;
        return UINT32_MAX;
    }
}

uintptr_t guarded_lookup_label(uintptr_t fn_addr, uint32_t label) {
    __try {
        return reinterpret_cast<uintptr_t(__fastcall*)(uint32_t, bool)>(fn_addr)(label, false);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

bool read_cstr(uintptr_t address, std::string& out) {
    if (!address) return false;
    std::array<char, 128> buf{};
    if (!vehicle_access::copy(address, buf.data(), buf.size())) return false;
    const auto end = std::find(buf.begin(), buf.end(), '\0');
    if (end == buf.begin() || end == buf.end()) return false;
    out.assign(buf.begin(), end);
    return true;
}

void ensure_known_initialized_locked() {
    if (g_known_initialized) return;
    g_known_initialized = true;
    g_known_models.reserve(sizeof(kStaticCatalog) / sizeof(kStaticCatalog[0]) + 64);
    for (const auto& p : kStaticCatalog) {
        g_known_models.push_back(p.model);
    }
    std::sort(g_known_models.begin(), g_known_models.end());
    g_known_models.erase(std::unique(g_known_models.begin(), g_known_models.end()), g_known_models.end());
}

void format_model_hex(uint64_t model, char* out, int cap) {
    if (!out || cap <= 0) return;
    std::snprintf(out, static_cast<size_t>(cap), "0x%016llX", static_cast<unsigned long long>(model));
}

void copy_text_clipped(const char* src, char* out, int cap) {
    if (!out || cap <= 0) return;
    if (!src) {
        out[0] = '\0';
        return;
    }
    std::snprintf(out, static_cast<size_t>(cap), "%s", src);
}

bool available() {
    for (uint64_t hash : {kCurrentVehicle, kSetPedIntoVehicle, kCoordinates, kHeading, kEntityModel,
                          kDoesEntityExist, kIsModelValid, kIsModelVehicle, kRequestModel,
                          kHasModelLoaded, kSetModelAsNoLongerNeeded, kRequestCollisionAtCoord}) {
        if (!nativeExists(hash)) return false;
    }
    return executable_rva(kSubmitRva) &&
           vehicle_access::signature(vehicle_access::guid_offset,
               {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x38, 0xC5, 0xF8, 0x57}) &&
           vehicle_access::resolver_available();
}

int count_for_category(int category) {
    constexpr int static_count = static_cast<int>(sizeof(kStaticCatalog) / sizeof(kStaticCatalog[0]));
    std::lock_guard<std::mutex> lock(g_mutex);
    const int runtime_count = static_cast<int>(g_runtime_models.size());
    if (category <= 0) {
        // Entry 0 in "Tümü" is always clone current/nearby vehicle.
        return 1 + static_count + runtime_count;
    }
    if (category >= kCategoryCount) return 0;
    const uint8_t target_cat = static_cast<uint8_t>(category - 1);
    int n = 0;
    for (const auto& item : kStaticCatalog) {
        if (item.category == target_cat) ++n;
    }
    if (target_cat == 24) {
        n += runtime_count;
    }
    return n;
}

bool info_for(int category, int index, uint64_t* out_model, char* out_display, int display_cap,
              char* out_internal, int internal_cap, uint32_t* out_preset = nullptr) {
    if (out_preset) *out_preset = 0;
    if (category == -1) {
        if (index < 0 || index >= kCategoryCount) return false;
        copy_text_clipped(kCategoryNames[index], out_display, display_cap);
        copy_text_clipped("", out_internal, internal_cap);
        if (out_model) *out_model = 0;
        return true;
    }
    if (index < 0) return false;
    constexpr int static_count = static_cast<int>(sizeof(kStaticCatalog) / sizeof(kStaticCatalog[0]));
    std::lock_guard<std::mutex> lock(g_mutex);
    if (category == 0) {
        if (index == 0) {
            if (out_model) *out_model = 0;
            copy_text_clipped("Yakındaki / mevcut araç", out_display, display_cap);
            copy_text_clipped("clone", out_internal, internal_cap);
            return true;
        }
        const int adj = index - 1;
        if (adj < static_count) {
            const auto& item = kStaticCatalog[adj];
            if (out_model) *out_model = item.model;
            if (out_preset) *out_preset = item.appearance_preset;
            copy_text_clipped(item.display_name, out_display, display_cap);
            copy_text_clipped(item.internal_name, out_internal, internal_cap);
            return true;
        }
        const int rt = adj - static_count;
        if (rt >= 0 && rt < static_cast<int>(g_runtime_models.size())) {
            const auto& item = g_runtime_models[static_cast<size_t>(rt)];
            if (out_model) *out_model = item.model;
            copy_text_clipped(item.display_name.c_str(), out_display, display_cap);
            copy_text_clipped(item.internal_name.c_str(), out_internal, internal_cap);
            return true;
        }
        return false;
    }
    if (category < 1 || category >= kCategoryCount) return false;
    const uint8_t target_cat = static_cast<uint8_t>(category - 1);
    int cur = 0;
    for (const auto& item : kStaticCatalog) {
        if (item.category != target_cat) continue;
        if (cur == index) {
            if (out_model) *out_model = item.model;
            if (out_preset) *out_preset = item.appearance_preset;
            copy_text_clipped(item.display_name, out_display, display_cap);
            copy_text_clipped(item.internal_name, out_internal, internal_cap);
            return true;
        }
        ++cur;
    }
    if (target_cat == 24) {
        const int rt = index - cur;
        if (rt >= 0 && rt < static_cast<int>(g_runtime_models.size())) {
            const auto& item = g_runtime_models[static_cast<size_t>(rt)];
            if (out_model) *out_model = item.model;
            copy_text_clipped(item.display_name.c_str(), out_display, display_cap);
            copy_text_clipped(item.internal_name.c_str(), out_internal, internal_cap);
            return true;
        }
    }
    return false;
}

void runtime_catalog_tick(Ped ped) {
    if (!ped.valid() || !nativeExists(kModelDisplayName) || !executable_rva(kLookupLabelRva)) return;
    const auto base = vehicle_access::base();
    if (!base) return;
    if (!g_scan.started) {
        g_scan.started = true;
        uintptr_t catalog = 0, storage = 0, offsets = 0;
        uint32_t capacity = 0, count = 0;
        if (!vehicle_access::read(base + kModelCatalogRva, catalog) || !catalog ||
            !vehicle_access::read(base + kModelStorageRva, storage) || !storage ||
            !vehicle_access::read(catalog + 0x10, capacity) ||
            !vehicle_access::read(catalog + 0x14, count) ||
            !vehicle_access::read(catalog + 0x18, offsets) ||
            count == 0 || count > 65536 || capacity > 65536 || count > capacity || !offsets ||
            offsets > UINTPTR_MAX - static_cast<uintptr_t>(count) * sizeof(uint32_t)) {
            return;
        }
        std::lock_guard<std::mutex> lock(g_mutex);
        ensure_known_initialized_locked();
        g_scan.catalog = catalog;
        g_scan.storage = storage;
        g_scan.offsets = offsets;
        g_scan.count = count;
        g_scan.next_index = 0;
        g_scan.next_batch_at = GetTickCount64() + 500;
        g_scan.active = true;
        return;
    }
    if (!g_scan.active) return;
    const ULONGLONG now = GetTickCount64();
    if (now < g_scan.next_batch_at) return;
    g_scan.next_batch_at = now + 80;

    uintptr_t catalog = 0, storage = 0, offsets = 0;
    uint32_t count = 0;
    if (!vehicle_access::read(base + kModelCatalogRva, catalog) ||
        !vehicle_access::read(base + kModelStorageRva, storage) ||
        !vehicle_access::read(g_scan.catalog + 0x14, count) ||
        !vehicle_access::read(g_scan.catalog + 0x18, offsets) ||
        catalog != g_scan.catalog || storage != g_scan.storage ||
        offsets != g_scan.offsets || count != g_scan.count) {
        g_scan.active = false;
        return;
    }

    constexpr uint32_t kBatchSize = 16;
    uint32_t processed = 0;
    while (g_scan.next_index < g_scan.count && processed++ < kBatchSize) {
        const uint32_t idx = g_scan.next_index++;
        uint32_t offset = 0;
        if (!vehicle_access::read(g_scan.offsets + static_cast<uintptr_t>(idx) * sizeof(offset), offset) ||
            !offset || offset > UINTPTR_MAX - g_scan.storage) {
            continue;
        }
        const uintptr_t entry = g_scan.storage + offset;
        if (entry > UINTPTR_MAX - 0x28) continue;
        uint8_t ready_flag = 0;
        uint64_t model = 0;
        if (!vehicle_access::read(entry + 0x19, ready_flag) || ready_flag != 1 ||
            !vehicle_access::read(entry + 0x20, model) || !model) {
            continue;
        }
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (std::binary_search(g_known_models.begin(), g_known_models.end(), model)) {
                continue;
            }
        }
        if (!vh::invoke<BOOL>(kIsModelValid, model) || !vh::invoke<BOOL>(kIsModelVehicle, model)) {
            continue;
        }
        std::string display;
        const uint32_t label = vh::invoke<uint32_t>(kModelDisplayName, model);
        if (label) {
            read_cstr(guarded_lookup_label(base + kLookupLabelRva, label), display);
        }
        char hexbuf[24]{};
        format_model_hex(model, hexbuf, static_cast<int>(sizeof(hexbuf)));
        RuntimeEntry rt{model, hexbuf, display.empty() ? std::string(hexbuf) : std::move(display)};
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            auto it = std::lower_bound(g_known_models.begin(), g_known_models.end(), model);
            if (it == g_known_models.end() || *it != model) {
                g_known_models.insert(it, model);
                g_runtime_models.push_back(std::move(rt));
            }
        }
    }
    if (g_scan.next_index >= g_scan.count) {
        g_scan.active = false;
    }
}

void finish_work(int status) {
    if (g_work.model && nativeExists(kSetModelAsNoLongerNeeded)) {
        vh::invoke<void>(kSetModelAsNoLongerNeeded, g_work.model);
    }
    g_work = {};
    g_busy.store(false, std::memory_order_release);
    g_terminal_status.store(status, std::memory_order_release);
}

uint64_t find_clone_model(Ped ped) {
    const Entity own = vh::invoke<Entity>(kCurrentVehicle, ped, FALSE);
    if (own.valid() && vh::invoke<BOOL>(kDoesEntityExist, own)) {
        return vh::invoke<uint64_t>(kEntityModel, own);
    }
    const Vector3 center = vh::invoke<Vector3>(kCoordinates, ped, TRUE);
    if (!is_finite_vec(center)) return 0;
    Entity nearby{};
    if (vehicle_access::nearest(center, own, nearby) && nearby.valid() &&
        vh::invoke<BOOL>(kDoesEntityExist, nearby)) {
        return vh::invoke<uint64_t>(kEntityModel, nearby);
    }
    return 0;
}

Vector3 compute_spawn_target(Ped ped, uint64_t model, float& out_heading, bool& out_is_boat) {
    const Entity in_veh = vh::invoke<Entity>(kCurrentVehicle, ped, FALSE);
    const Vector3 pos = vh::invoke<Vector3>(kCoordinates, ped, TRUE);
    out_heading = vh::invoke<float>(kHeading, ped);
    const float distance = in_veh.valid() ? 9.5f : 7.0f;
    const float fx = -std::sin(out_heading);
    const float fy = std::cos(out_heading);
    Vector3 target{pos.x + fx * distance, pos.y + fy * distance, pos.z + 0.8f, 0.0f};

    out_is_boat = nativeExists(kIsModelBoat) && vh::invoke<BOOL>(kIsModelBoat, model);
    if (out_is_boat && nativeExists(kGetWaterHeight)) {
        for (float d : {distance, 14.0f, 24.0f, 38.0f}) {
            Vector3 probe{pos.x + fx * d, pos.y + fy * d, pos.z + 5.0f, 0.0f};
            alignas(16) float water_z = 0.0f;
            if (vh::invoke<BOOL>(kGetWaterHeight, probe, reinterpret_cast<Any>(&water_z)) &&
                std::isfinite(water_z) && std::abs(water_z - pos.z) < 25.0f) {
                target.x = probe.x;
                target.y = probe.y;
                target.z = water_z + 0.4f;
                return target;
            }
        }
    }
    if (!out_is_boat && nativeExists(kGetGroundZ)) {
        Vector3 probe{target.x, target.y, pos.z + 50.0f, 0.0f};
        alignas(16) float ground_z = 0.0f;
        alignas(16) Vector3 normal{};
        if (vh::invoke<BOOL>(kGetGroundZ, probe, reinterpret_cast<Any>(&ground_z), reinterpret_cast<Any>(&normal)) &&
            std::isfinite(ground_z) && std::abs(ground_z - pos.z) < 12.0f) {
            target.z = ground_z + 0.4f;
        }
    }
    return target;
}

// Returns -1 if pool changed incompatibly, 0 while waiting, 1 if matching vehicle found.
int find_spawned_vehicle(Entity& out_vehicle) {
    vehicle_access::Pool current{};
    if (!read_pool(current) || current.storage != g_work.pool.storage ||
        current.slots != g_work.pool.slots || current.capacity != g_work.pool.capacity) {
        return -1;
    }
    std::vector<uint32_t> after;
    if (!read_pool_slots(current, after)) return -1;

    float best_dist_sq = 25.0f * 25.0f;
    Entity best{};
    for (size_t i = 0; i < after.size(); ++i) {
        if (after[i] == g_work.before_slots[i] ||
            !vehicle_access::slot_is_live(after[i], current.required_flags)) {
            continue;
        }
        const uintptr_t entity_addr = current.storage + i * current.stride;
        uint8_t entity_type = 0;
        uintptr_t archetype = 0;
        uint64_t model = 0;
        if (!vehicle_access::read(entity_addr + 0x30, entity_type) || entity_type != 2 ||
            !vehicle_access::read(entity_addr + 0x20, archetype) ||
            !vehicle_access::read(archetype ? archetype + 0x60 : 0, model) ||
            model != g_work.model) {
            continue;
        }
        const Entity candidate = vehicle_access::guid(entity_addr);
        if (!candidate.valid() || !vh::invoke<BOOL>(kDoesEntityExist, candidate)) continue;
        const Vector3 p = vh::invoke<Vector3>(kCoordinates, candidate, TRUE);
        if (!is_finite_vec(p)) continue;
        const float dx = p.x - g_work.target.x;
        const float dy = p.y - g_work.target.y;
        const float dz = p.z - g_work.target.z;
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > best_dist_sq) continue;
        uint32_t stable = 0;
        if (!vehicle_access::read(current.slots + i * sizeof(stable), stable) || stable != after[i]) {
            continue;
        }
        best_dist_sq = d2;
        best = candidate;
    }
    if (best.valid()) {
        out_vehicle = best;
        return 1;
    }
    return 0;
}

void record_model_speed(uint64_t model, int kmh) {
    if (!model || kmh <= 0 || kmh > 999) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    for (auto& kv : g_model_max_speeds) {
        if (kv.first == model) {
            kv.second = kmh;
            return;
        }
    }
    g_model_max_speeds.emplace_back(model, kmh);
}

int cached_model_speed_kmh(int category, int index) {
    uint64_t model = 0;
    char unused[4]{};
    if (!info_for(category, index, &model, unused, sizeof(unused), unused, sizeof(unused)) || !model) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    for (const auto& kv : g_model_max_speeds) {
        if (kv.first == model) return kv.second;
    }
    return 0;
}

void sample_live_stats(Ped ped, Entity preferred_vehicle) {
    const ULONGLONG now = GetTickCount64();
    if (now - g_last_stats_sample < 150) return;
    g_last_stats_sample = now;

    Entity veh = preferred_vehicle;
    if ((!veh.valid() || !vh::invoke<BOOL>(kDoesEntityExist, veh)) && ped.valid() &&
        nativeExists(kCurrentVehicle)) {
        veh = vh::invoke<Entity>(kCurrentVehicle, ped, FALSE);
    }
    if (!veh.valid() || !vh::invoke<BOOL>(kDoesEntityExist, veh)) {
        g_live_valid.store(false, std::memory_order_release);
        return;
    }
    int max_kmh = 0;
    if (nativeExists(kGetVehicleEstimatedMaxSpeed)) {
        const float mps = vh::invoke<float>(kGetVehicleEstimatedMaxSpeed, veh);
        if (std::isfinite(mps) && mps > 0.0f && mps < 300.0f) {
            max_kmh = static_cast<int>(std::lround(mps * 3.6f));
            if (nativeExists(kEntityModel)) {
                const uint64_t model = vh::invoke<uint64_t>(kEntityModel, veh);
                record_model_speed(model, max_kmh);
            }
        }
    }
    int body_pct = -1;
    if (nativeExists(kGetVehicleBodyHealth)) {
        const float h = vh::invoke<float>(kGetVehicleBodyHealth, veh);
        if (std::isfinite(h) && h >= 0.0f) {
            const float pct = h <= 1.05f ? h * 100.0f : h * 0.1f;
            body_pct = std::clamp(static_cast<int>(std::lround(pct)), 0, 100);
        }
    }
    if (max_kmh > 0 || body_pct >= 0) {
        g_live_max_speed_kmh.store(max_kmh, std::memory_order_release);
        g_live_body_pct.store(body_pct, std::memory_order_release);
        g_live_valid.store(true, std::memory_order_release);
    } else {
        g_live_valid.store(false, std::memory_order_release);
    }
}

std::vector<uint32_t> fitted_mod_items(Entity vehicle) {
    alignas(16) uintptr_t out[8]{};
    vh::invoke<void>(kGetVehicleModItems, vehicle, reinterpret_cast<Any>(out));
    // The managed array has a 64-bit count at +0x10 and 32-bit entries at +0x28.
    uint64_t count = 0;
    if (!out[0] || !vehicle_access::read(out[0] + 0x10, count) || count == 0 || count > 1024) return {};
    std::vector<uint32_t> items(static_cast<size_t>(count));
    if (!vehicle_access::copy(out[0] + 0x28, items.data(), items.size() * sizeof(uint32_t))) return {};
    items.erase(std::remove(items.begin(), items.end(), 0u), items.end());
    std::sort(items.begin(), items.end());
    return items;
}

void tick(Ped ped, Entity preferred_vehicle = Entity{}) {
    runtime_catalog_tick(ped);
    sample_live_stats(ped, preferred_vehicle);

    QueuedRequest req{};
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_queued.pending && !g_work.active) {
            req = g_queued;
            g_queued.pending = false;
        }
    }

    if (req.pending) {
        if (!ped.valid() || !vh::invoke<BOOL>(kDoesEntityExist, ped)) {
            g_terminal_status.store(StatusNotReady, std::memory_order_release);
            return;
        }
        if (!available()) {
            g_terminal_status.store(StatusRejected, std::memory_order_release);
            return;
        }
        if (req.appearance_preset && (!nativeExists(kApplyVehiclePreset) || !nativeExists(kGetVehicleModItems))) {
            g_terminal_status.store(StatusPresetUnavailable, std::memory_order_release);
            return;
        }
        uint64_t model = req.model;
        if (req.clone_current) {
            model = find_clone_model(ped);
            if (!model) {
                g_terminal_status.store(StatusNoCloneSource, std::memory_order_release);
                return;
            }
        }
        if (!model || !vh::invoke<BOOL>(kIsModelValid, model) || !vh::invoke<BOOL>(kIsModelVehicle, model)) {
            g_terminal_status.store(StatusInvalidModel, std::memory_order_release);
            return;
        }
        float heading = 0.0f;
        bool is_boat = false;
        const Vector3 target = compute_spawn_target(ped, model, heading, is_boat);
        if (!is_finite_vec(target) || !std::isfinite(heading)) {
            g_terminal_status.store(StatusNotReady, std::memory_order_release);
            return;
        }
        g_work = {};
        g_work.active = true;
        g_work.is_boat = is_boat;
        g_work.enter_vehicle = req.enter_vehicle;
        g_work.ped = ped;
        g_work.model = model;
        g_work.appearance_preset = req.appearance_preset;
        g_work.target = target;
        g_work.heading = heading;
        g_work.started_at = GetTickCount64();
        g_busy.store(true, std::memory_order_release);
        vh::invoke<void>(kRequestModel, model, BOOL{TRUE});
        vh::invoke<void>(kRequestCollisionAtCoord, target);
        return;
    }

    if (!g_work.active) return;

    const ULONGLONG now = GetTickCount64();
    if (!ped.valid() || ped != g_work.ped || !vh::invoke<BOOL>(kDoesEntityExist, ped)) {
        finish_work(StatusNotReady);
        return;
    }
    if (now - g_work.started_at > 15000) {
        finish_work(g_work.submitted ? StatusPoolTimeout : StatusLoadTimeout);
        return;
    }
    if (now < g_work.next_poll_at) return;
    g_work.next_poll_at = now + 50;

    vh::invoke<void>(kRequestCollisionAtCoord, g_work.target);

    if (!g_work.submitted) {
        if (!vh::invoke<BOOL>(kHasModelLoaded, g_work.model)) return;
        if (!read_pool(g_work.pool) || !read_pool_slots(g_work.pool, g_work.before_slots)) {
            finish_work(StatusPoolTimeout);
            return;
        }
        Request r{};
        r.model = g_work.model;
        r.position = g_work.target;
        r.heading = g_work.heading;
        r.mods = r.inline_mods;
        r.flags[0x3A - 0x38] = 1;
        r.flags[0x45 - 0x38] = 1;
        int status = 0;
        const uint32_t id = guarded_submit(vehicle_access::base() + kSubmitRva, &r, &status);
        if (status == 1 && id == UINT32_MAX) {
            g_work.next_poll_at = now + 150;
            return;
        }
        if (status != 5 || id == UINT32_MAX) {
            finish_work(StatusRejected);
            return;
        }
        g_work.request_id = id;
        g_work.submitted = true;
        g_work.submitted_at = now;
        return;
    }

    if (!g_work.postprocess_started) {
        if (!g_work.result_vehicle.valid()) {
            const int match = find_spawned_vehicle(g_work.result_vehicle);
            if (match < 0) {
                finish_work(StatusPoolTimeout);
                return;
            }
            if (match == 0) return;
            g_work.preset_started_at = now;
        }
        const Entity spawned = g_work.result_vehicle;
        if (g_work.appearance_preset) {
            if (!vh::invoke<BOOL>(kDoesEntityExist, spawned)) {
                finish_work(StatusPresetUnconfirmed);
                return;
            }
            auto items = fitted_mod_items(spawned);
            if (g_work.original_mod_items.empty()) {
                if (items.empty()) {
                    if (now - g_work.preset_started_at >= 500) finish_work(StatusPresetUnconfirmed);
                    return;
                }
                g_work.original_mod_items = std::move(items);
                g_work.preset_started_at = now;
                vh::invoke<void>(kApplyVehiclePreset, spawned, g_work.appearance_preset);
                return;
            }
            // A parts change is observable, but the native does not report the applied preset ID.
            if (items.empty() || items == g_work.original_mod_items) {
                if (now - g_work.preset_started_at >= 2000) finish_work(StatusPresetUnconfirmed);
                return;
            }
        }

        g_work.postprocess_started = true;
        g_work.post_started_at = now;

        // Release model right away now that the entity exists.
        if (nativeExists(kGetVehicleEstimatedMaxSpeed)) {
            const float mps = vh::invoke<float>(kGetVehicleEstimatedMaxSpeed, spawned);
            if (std::isfinite(mps) && mps > 0.0f && mps < 300.0f) {
                record_model_speed(g_work.model, static_cast<int>(std::lround(mps * 3.6f)));
            }
        }
        vh::invoke<void>(kSetModelAsNoLongerNeeded, g_work.model);
        g_work.model = 0;

        // Place land vehicles safely on ground.
        if (!g_work.is_boat && nativeExists(kSetVehicleOnGround)) {
            vh::invoke<BOOL>(kSetVehicleOnGround, spawned, BOOL{TRUE}, 0, BOOL{FALSE});
            g_work.ground_applied = true;
        }

        // Remove any tracker if present (clean spawned car).
        uint32_t tracker_part = 0, tracker_handle = 0;
        if (nativeExists(kRemoveVehicleMod) &&
            vehicle_access::read_tracker(spawned, tracker_part, tracker_handle) == 1) {
            vh::invoke<void>(kRemoveVehicleMod, spawned, static_cast<int32_t>(tracker_part));
            g_work.tracker_removed = true;
        }
        g_work.tracker_checked = true;

        // Unlock doors and clear hotwire flags before seating.
        g_work.unlock_requested = vehicle_access::unlock(spawned);

        if (g_work.enter_vehicle) {
            vh::invoke<void>(kSetPedIntoVehicle, g_work.ped, spawned, -1);
            g_work.seat_warped = true;
        }
        return;
    }

    // Confirm postprocessing (unlocked + seated if requested).
    if (!vh::invoke<BOOL>(kDoesEntityExist, g_work.result_vehicle)) {
        finish_work(StatusPoolTimeout);
        return;
    }
    bool unlocked_ok = true;
    if (g_work.unlock_requested) {
        vehicle_access::LockState lock{};
        unlocked_ok = vehicle_access::read_lock(g_work.result_vehicle, lock) && vehicle_access::unlocked(lock);
        if (!unlocked_ok && now - g_work.post_started_at < 600) {
            vehicle_access::unlock(g_work.result_vehicle);
        }
    }
    bool seated_ok = true;
    if (g_work.enter_vehicle) {
        const Entity cur = vh::invoke<Entity>(kCurrentVehicle, g_work.ped, FALSE);
        seated_ok = (cur == g_work.result_vehicle);
        if (!seated_ok && !g_work.seat_retried && unlocked_ok && now - g_work.post_started_at >= 200) {
            g_work.seat_retried = true;
            vh::invoke<void>(kSetPedIntoVehicle, g_work.ped, g_work.result_vehicle, -1);
        }
    }
    if (unlocked_ok && seated_ok) {
        finish_work(g_work.enter_vehicle ? StatusSpawnedAndSeated : StatusSpawned);
        return;
    }
    if (now - g_work.post_started_at >= 2000) {
        finish_work(seated_ok ? StatusSpawned : StatusPartial);
    }
}

void release() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_queued = {};
    if (g_work.active) {
        if (g_work.model && nativeExists(kSetModelAsNoLongerNeeded)) {
            vh::invoke<void>(kSetModelAsNoLongerNeeded, g_work.model);
        }
        g_work = {};
    }
    g_busy.store(false, std::memory_order_release);
    g_terminal_status.store(0, std::memory_order_release);
    g_live_valid.store(false, std::memory_order_release);
}

int enqueue(int category, int index, bool enter_vehicle) {
    if (!available()) return 0;
    if (g_busy.load(std::memory_order_acquire)) return -1;
    uint64_t model = 0;
    uint32_t appearance_preset = 0;
    char unused[4]{};
    if (!info_for(category, index, &model, unused, sizeof(unused), unused, sizeof(unused), &appearance_preset)) {
        return 0;
    }
    const bool is_clone = (category == 0 && index == 0);
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_queued.pending || g_busy.load(std::memory_order_acquire)) return -1;
    g_terminal_status.store(0, std::memory_order_release);
    g_queued.pending = true;
    g_queued.clone_current = is_clone;
    g_queued.enter_vehicle = enter_vehicle;
    g_queued.model = model;
    g_queued.appearance_preset = appearance_preset;
    return 1;
}

int control(int op, int arg1, int arg2) {
    switch (op) {
    case 0: return available() ? 1 : 0;
    case 1: return count_for_category(arg1);
    case 2: return enqueue(arg1, arg2 & 0xFFFF, (arg2 & 0x10000) != 0);
    case 3: return g_terminal_status.exchange(0, std::memory_order_acq_rel);
    case 4: return g_busy.load(std::memory_order_acquire) ? 1 : 0;
    case 5: return kCategoryCount;
    case 7: return cached_model_speed_kmh(arg1, arg2);
    default: return 0;
    }
}

int live_stats(int* max_speed_kmh, int* body_pct) {
    if (!g_live_valid.load(std::memory_order_acquire)) return 0;
    if (max_speed_kmh) *max_speed_kmh = g_live_max_speed_kmh.load(std::memory_order_acquire);
    if (body_pct) *body_pct = g_live_body_pct.load(std::memory_order_acquire);
    return 1;
}

} // namespace vehicle_spawn
