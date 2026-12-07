// Vehicle spawning. EXPERIMENTAL and switched off (vehicle_spawn_enabled): create + register never
// inserts the vehicle into the world, and the title crashes a little later. While off, the feature
// reports unavailable and no vehicle hook is installed.
//
// The vehicle pool (image+0xABBE7D0 -> pool: +0x00 items, +0x08 item size, +0x0C capacity) holds
// 0x100-byte entities laid out like the player: +0x20 model info, +0x40 sector-encoded matrix.
// Vehicle model infos have the vtable below; +0x5C is the registry model id (tag 0x0B | 22-bit
// index) that creation descriptors use. (+0x58 is the asset/streaming id, tag 0x01: not a model id.)
// The title creates vehicles from a creation descriptor: +0x630 model id, +0x634 spawn type,
// +0x650 world matrix (rows of 16 bytes, position row at +0x680). create(desc) returns the vehicle,
// then register(manager, vehicle, desc, -1) queues it into the world and keeps the desc pointer.
#include "game.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

namespace game {
namespace {

constexpr bool vehicle_spawn_enabled = false;

constexpr uintptr_t vehicle_model_info_vtable_rva = 0x063E5DE0;
constexpr uintptr_t model_info_name_hash_offset = 0x118; // joaat(model name)
// Model registry (0x144E929D0): validity bitmap pointer, model info table pointer, entry stride.
constexpr uintptr_t model_bitmap_rva = 0x076D5CC0;
constexpr uintptr_t model_table_rva = 0x076D5C98;
constexpr uintptr_t model_stride_rva = 0x076D5CA0;
constexpr uintptr_t vehicle_create_rva = 0x02363CB0;     // vehicle* (desc*)
constexpr uintptr_t vehicle_register_rva = 0x00A7E7E0;   // bool (manager*, vehicle*, desc*, int slot)
constexpr uintptr_t vehicle_manager_rva = 0x099AAD30;    // manager* global used by the title's spawner
constexpr size_t descriptor_size = 0x800;
constexpr uintptr_t descriptor_model_offset = 0x630;
constexpr uintptr_t descriptor_type_offset = 0x634;
constexpr uintptr_t descriptor_matrix_offset = 0x650;
constexpr uint32_t parked_request_type = 12; // creation request +0x634 for parked (empty) vehicles
constexpr float spawn_distance = 8.0f;
constexpr float spawn_clearance = 5.0f; // never drop a vehicle within this of a recent spawn (overlap asserts)

constexpr std::array<code_signature, 2> signatures = {{
    {vehicle_create_rva, {0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCE, 0xE8, 0xD3, 0xFF, 0xFF}},
    {vehicle_register_rva, {0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x4C, 0x89, 0xC3, 0x48, 0x89}},
}};

using vehicle_create_fn = uintptr_t(__fastcall*)(void* descriptor);
using vehicle_register_fn = uint8_t(__fastcall*)(void* manager, uintptr_t vehicle, void* descriptor, int32_t slot);

vehicle_create_fn original_vehicle_create = nullptr;
// Per-model cache of genuine parked-car requests (type 12): spawning model X reuses the title's own
// descriptor for X, so nothing sized for another model leaks in. Guarded by template_lock.
struct model_template {
    uint32_t model_id; // 0 = unused slot
    uint8_t bytes[descriptor_size]; // copied into an aligned spawn buffer before use
    // Deep copies of the request's heap arrays (the originals are freed once the title used them):
    // +0xCC count / +0xD0 pointer to 4-byte entries, +0x144 count / +0x148 pointer to 8-byte entries.
    uint32_t array_d0[256];
    uint64_t array_148[512];
};
std::array<model_template, 96> model_templates{};
size_t model_template_count = 0;
std::atomic<bool> template_ready{false};
std::atomic<bool> template_lock{false};
// register() keeps a pointer to the descriptor, so each spawn gets its own long-lived buffer.
struct alignas(16) descriptor_buffer {
    uint8_t bytes[descriptor_size];
};
std::array<descriptor_buffer, 16> spawn_descriptors{};
size_t next_descriptor = 0;
std::mutex spawn_mutex;
bool spawn_queued=false;
uint32_t spawn_model_id=0;
victory_game_result spawn_result=VICTORY_GAME_IDLE;
thread_local bool inside_our_spawn = false;
// Spots of recent spawns (title thread only).
std::array<world_position, 8> recent_spawns{};
size_t recent_spawn_count = 0;
size_t next_recent_spawn = 0;
int spawn_faults = 0; // in a row; title thread only

// The models that can be spawned right now, for the API (render thread only).
std::array<victory_vehicle_model, 96> models{};
uint32_t model_count = 0;
float models_timer = 0.0f;

void lock_template() {
    while (template_lock.exchange(true, std::memory_order_acquire)) {
        YieldProcessor();
    }
}

void unlock_template() {
    template_lock.store(false, std::memory_order_release);
}

// Runs whenever the title creates a vehicle. Keeps a copy of the latest parked-car request
// descriptor of each model (type 12: empty, stationary vehicle) as the template for spawns.
uintptr_t __fastcall vehicle_create_detour(void* descriptor) {
    if (!inside_our_spawn && descriptor) {
        static thread_local std::array<uint8_t, descriptor_size> scratch{};
        uint32_t request_type = 0;
        if (host::read_memory(reinterpret_cast<uintptr_t>(descriptor), scratch.data(), scratch.size())) {
            std::memcpy(&request_type, scratch.data() + descriptor_type_offset, sizeof(request_type));
        }
        if (request_type == parked_request_type) {
            uint32_t model_id = 0;
            std::memcpy(&model_id, scratch.data() + descriptor_model_offset, sizeof(model_id));
            lock_template();
            size_t slot = model_template_count;
            for (size_t i = 0; i < model_template_count; ++i) {
                if (model_templates[i].model_id == model_id) {
                    slot = i; // refresh with the newest request for this model
                }
            }
            uint32_t count_d0 = 0;
            uint32_t count_148 = 0;
            uintptr_t ptr_d0 = 0;
            uintptr_t ptr_148 = 0;
            std::memcpy(&count_d0, scratch.data() + 0xCC, sizeof(count_d0));
            std::memcpy(&ptr_d0, scratch.data() + 0xD0, sizeof(ptr_d0));
            std::memcpy(&count_148, scratch.data() + 0x144, sizeof(count_148));
            std::memcpy(&ptr_148, scratch.data() + 0x148, sizeof(ptr_148));
            const bool arrays_fit = count_d0 <= 256 && count_148 <= 512;
            bool stored = false;
            if (slot < model_templates.size() && model_id && arrays_fit) {
                model_template& t = model_templates[slot];
                const bool copied =
                    (!count_d0 || (ptr_d0 && host::read_memory(ptr_d0, t.array_d0, count_d0 * 4ULL))) &&
                    (!count_148 || (ptr_148 && host::read_memory(ptr_148, t.array_148, count_148 * 8ULL)));
                if (copied) {
                    t.model_id = model_id;
                    std::memcpy(t.bytes, scratch.data(), scratch.size());
                    const uintptr_t own_d0 = count_d0 ? reinterpret_cast<uintptr_t>(t.array_d0) : 0;
                    const uintptr_t own_148 = count_148 ? reinterpret_cast<uintptr_t>(t.array_148) : 0;
                    std::memcpy(t.bytes + 0xD0, &own_d0, sizeof(own_d0));
                    std::memcpy(t.bytes + 0x148, &own_148, sizeof(own_148));
                    model_template_count = (std::max)(model_template_count, slot + 1);
                    stored = true;
                }
            }
            unlock_template();
            if (stored) {
                template_ready.store(true, std::memory_order_release);
            }
        }
    }
    return original_vehicle_create(descriptor);
}

// Fills a descriptor (copied from the template) to create model_id in front of the player; writes
// the chosen spot to *target.
victory_game_result prepare_descriptor(uint8_t* descriptor, uint32_t model_id, world_position* target) {
    uintptr_t entity = 0;
    uintptr_t controller = 0;
    world_position player{};
    std::array<float, 16> m{};
    if (!local_player_body(&entity, &controller) || !read_matrix_world(entity + entity_matrix_offset, &player) ||
        !host::read_memory(entity + entity_matrix_offset, m.data(), sizeof(m))) {
        return VICTORY_GAME_NO_PLAYER;
    }

    const float forward_length = std::sqrt(m[4] * m[4] + m[5] * m[5]);
    const float fx = forward_length > 0.01f ? m[4] / forward_length : 0.0f;
    const float fy = forward_length > 0.01f ? m[5] / forward_length : 1.0f;
    // Spot in front of the player, shifted sideways (to the right) while a recent spawn occupies it.
    float target_x = player.x + fx * spawn_distance;
    float target_y = player.y + fy * spawn_distance;
    const auto occupied = [&](float x, float y) {
        for (size_t i = 0; i < recent_spawn_count; ++i) {
            const float dx = recent_spawns[i].x - x;
            const float dy = recent_spawns[i].y - y;
            if (std::sqrt(dx * dx + dy * dy) < spawn_clearance) {
                return true;
            }
        }
        return false;
    };
    int shifts = 0;
    while (occupied(target_x, target_y)) {
        if (++shifts > 4) {
            return VICTORY_GAME_NO_SPACE;
        }
        target_x += fy * spawn_clearance; // (fy, -fx) is the right-hand side of (fx, fy)
        target_y -= fx * spawn_clearance;
    }
    float matrix[15] = {
        m[0], m[1], m[2], 0.0f,   // right
        m[4], m[5], m[6], 0.0f,   // forward
        m[8], m[9], m[10], 0.0f,  // up
        target_x, target_y, player.z + 0.5f,
    };
    std::memcpy(descriptor + descriptor_model_offset, &model_id, sizeof(model_id));
    std::memcpy(descriptor + descriptor_matrix_offset, matrix, sizeof(matrix)); // keeps the request's 4th float
    // The descriptor comes from a genuine request for this same model, so its model-specific setup
    // (arrays at +0xCC, +0x144, +0x354 and extras at +0x7C, copied by 0x140F3EC60) stays coherent.
    *target = {target_x, target_y, player.z + 0.5f};
    return VICTORY_GAME_OK;
}

// Fault details from the last guarded spawn (code, faulting RVA, accessed address).
uint32_t fault_code = 0;
uintptr_t fault_rva = 0;
uintptr_t fault_address = 0;

int record_fault(EXCEPTION_POINTERS* info) {
    fault_code = info->ExceptionRecord->ExceptionCode;
    const auto at = reinterpret_cast<uintptr_t>(info->ExceptionRecord->ExceptionAddress);
    fault_rva = at >= image_base && at < image_base + expected_image_size ? at - image_base : at;
    fault_address = info->ExceptionRecord->NumberParameters >= 2
        ? static_cast<uintptr_t>(info->ExceptionRecord->ExceptionInformation[1])
        : 0;
    return EXCEPTION_EXECUTE_HANDLER;
}

victory_game_result guarded_spawn(void* descriptor, uintptr_t* vehicle) {
    __try {
        *vehicle = original_vehicle_create(descriptor);
        if (!*vehicle) {
            return VICTORY_GAME_REFUSED;
        }
        void* manager = *reinterpret_cast<void**>(image_base + vehicle_manager_rva);
        if (manager) {
            title_function<vehicle_register_fn>(vehicle_register_rva)(manager, *vehicle, descriptor, -1);
        }
        return VICTORY_GAME_OK;
    } __except (record_fault(GetExceptionInformation())) {
        return VICTORY_GAME_FAULT;
    }
}

// Title thread (frame tick).
victory_game_result perform_spawn(uint32_t model_id) {
    if (!template_ready.load(std::memory_order_acquire)) {
        return VICTORY_GAME_NOT_READY;
    }
    uint8_t* descriptor = spawn_descriptors[next_descriptor++ % spawn_descriptors.size()].bytes;
    bool found = false;
    lock_template();
    for (size_t i = 0; i < model_template_count && !found; ++i) {
        if (model_templates[i].model_id == model_id) {
            std::memcpy(descriptor, model_templates[i].bytes, descriptor_size);
            found = true;
        }
    }
    unlock_template();
    if (!found) {
        return VICTORY_GAME_INVALID_ARGUMENT; // no spawn data for this model (any more)
    }
    world_position target{};
    if (const victory_game_result prepared = prepare_descriptor(descriptor, model_id, &target);
        prepared != VICTORY_GAME_OK) {
        return prepared;
    }
    uintptr_t vehicle = 0;
    inside_our_spawn = true;
    const victory_game_result result = guarded_spawn(descriptor, &vehicle);
    inside_our_spawn = false;
    if (result == VICTORY_GAME_OK) {
        spawn_faults = 0;
        recent_spawns[next_recent_spawn] = target;
        next_recent_spawn = (next_recent_spawn + 1) % recent_spawns.size();
        recent_spawn_count = (std::min)(recent_spawn_count + 1, recent_spawns.size());
        log("spawned vehicle %p (model id %08X) at (%.1f, %.1f, %.1f)", reinterpret_cast<void*>(vehicle), model_id,
            target.x, target.y, target.z);
    } else if (result == VICTORY_GAME_REFUSED) {
        spawn_faults = 0;
        log("the title refused to create model id %08X", model_id);
    } else {
        // A fault is caught by the guard; only give up after several in a row.
        warn("vehicle spawn faulted (model id %08X): exception %08X at RVA %llX, address %llX", model_id, fault_code,
            static_cast<unsigned long long>(fault_rva), static_cast<unsigned long long>(fault_address));
        if (++spawn_faults >= 3) {
            set_available(VICTORY_GAME_FEATURE_VEHICLES, false);
            warn("vehicle spawning disabled after 3 faults in a row");
        }
    }
    return result;
}

// Model info for a registry model id (mirror of 0x144E929D0, reads only).
uintptr_t model_info_for(uint32_t model_id) {
    const uint32_t index = model_id & 0x3FFFFF;
    uintptr_t bitmap = 0;
    uintptr_t table = 0;
    uint32_t stride = 0;
    uint8_t bits = 0;
    uintptr_t info = 0;
    if (index == 0x3FFFFF || !read(image_base + model_bitmap_rva, &bitmap) || !read(image_base + model_table_rva, &table) ||
        !read(image_base + model_stride_rva, &stride) || !bitmap || !table || !read(bitmap + (index >> 3), &bits) ||
        !((bits >> (index & 7)) & 1) || !read(table + static_cast<uintptr_t>(index) * stride, &info)) {
        return 0;
    }
    return info;
}

// Spawnable models: those the title recently created as parked cars (a genuine request is cached).
void refresh_models() {
    std::array<uint32_t, 96> ids{};
    size_t id_count = 0;
    lock_template();
    for (size_t i = 0; i < model_template_count && id_count < ids.size(); ++i) {
        ids[id_count++] = model_templates[i].model_id;
    }
    unlock_template();
    uint32_t count = 0;
    const uintptr_t model_vtable = image_base + vehicle_model_info_vtable_rva;
    for (size_t i = 0; i < id_count; ++i) {
        const uintptr_t info = model_info_for(ids[i]);
        uintptr_t info_vtable = 0;
        uint32_t name_hash = 0;
        if (!info || !read(info, &info_vtable) || info_vtable != model_vtable ||
            !read(info + model_info_name_hash_offset, &name_hash)) {
            continue;
        }
        models[count++] = {ids[i], name_hash};
    }
    model_count = count;
}

} // namespace

bool bind_vehicles() {
    if (!vehicle_spawn_enabled) {
        return false;
    }
    uintptr_t mismatch = 0;
    if (!signatures_match(signatures, &mismatch)) {
        warn("vehicles locked: code does not match at RVA %08llX", static_cast<unsigned long long>(mismatch));
        return false;
    }
    if (!hook(vehicle_create_rva, reinterpret_cast<void*>(&vehicle_create_detour),
            reinterpret_cast<void**>(&original_vehicle_create)) ||
        !ensure_title_tick()) {
        warn("vehicles locked: the hooks could not be installed");
        return false;
    }
    log("vehicle spawn hooks installed");
    return true;
}

void vehicles_frame(float delta) {
    if (!is_available(VICTORY_GAME_FEATURE_VEHICLES)) {
        return;
    }
    models_timer -= delta;
    if (models_timer <= 0.0f) {
        models_timer = 2.0f;
        refresh_models();
    }
}

void vehicles_title_tick() {
    if constexpr (!vehicle_spawn_enabled) return;
    uint32_t model_id;
    {
        std::lock_guard lock(spawn_mutex);
        if (!spawn_queued) return;
        model_id=spawn_model_id;
        spawn_queued=false;
    }
    const auto result=perform_spawn(model_id);
    std::lock_guard lock(spawn_mutex);
    spawn_result=result;
}

uint32_t VICTORY_MOD_CALL api_vehicle_model_count() {
    return is_available(VICTORY_GAME_FEATURE_VEHICLES) ? model_count : 0;
}

victory_game_result VICTORY_MOD_CALL api_vehicle_model_info(uint32_t index, victory_vehicle_model* out) {
    if (!out || index >= api_vehicle_model_count()) {
        return VICTORY_GAME_INVALID_ARGUMENT;
    }
    *out = models[index];
    return VICTORY_GAME_OK;
}

victory_game_result VICTORY_MOD_CALL api_spawn_vehicle(uint32_t model_id) {
    if (!is_available(VICTORY_GAME_FEATURE_VEHICLES)) {
        return VICTORY_GAME_UNAVAILABLE;
    }
    std::lock_guard lock(spawn_mutex);
    if (spawn_result!=VICTORY_GAME_IDLE) return VICTORY_GAME_NOT_READY;
    spawn_model_id=model_id;
    spawn_result=VICTORY_GAME_PENDING;
    spawn_queued=true;
    return VICTORY_GAME_PENDING;
}

victory_game_result VICTORY_MOD_CALL api_spawn_vehicle_result(uint32_t* model_id) {
    std::lock_guard lock(spawn_mutex);
    if (model_id) *model_id=spawn_model_id;
    const auto result=spawn_result;
    if (result!=VICTORY_GAME_PENDING) {
        spawn_result=VICTORY_GAME_IDLE;
        spawn_model_id=0;
    }
    return result;
}

} // namespace game
