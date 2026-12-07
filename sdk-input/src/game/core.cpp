// Binding to the title image, the local player, teleport, the world clock, and the API table.
#include "game.h"
#include "teleport_write.h"

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace game {

uintptr_t image_base = 0;

namespace {

constexpr uintptr_t world_hour_rva = 0x0AB5CDD0; // uint32 hour, then uint32 minute

// The player's matrix at entity+0x40 (rows of 16 bytes) is sector-encoded: the position row at
// +0x70 holds float local x, y, z and int16 sector x, y; world = local + sector * 32. A direct
// write only moves the entity (the map arrow); the character controller (entity+0x38) keeps its
// own sector-encoded matrix at +0x50 (position row +0x80) and the physics capsule's world-space
// position at +0x90. Writing all three at once is a full teleport; the title streams the
// destination and lands the player.
constexpr uintptr_t entity_position_offset = 0x70;
constexpr uintptr_t entity_controller_offset = 0x38;
constexpr uintptr_t controller_matrix_offset = 0x50;
constexpr uintptr_t controller_position_offset = 0x80;
constexpr uintptr_t controller_capsule_offset = 0x90;
constexpr float sector_size = 32.0f;
// Map waypoint: float x, y and the ground z under it; (0, 0) when none was ever placed.
constexpr uintptr_t waypoint_rva = 0x076CFCE0;

constexpr uintptr_t entity_from_handle_rva = 0x050AB0D0; // entity* (uint32 handle)
constexpr code_signature entity_from_handle_signature = {
    entity_from_handle_rva, {0x48, 0x83, 0xEC, 0x28, 0xE8, 0x17, 0x00, 0x00, 0x00, 0x48, 0x85, 0xC0}};
using entity_from_handle_fn = uintptr_t(__fastcall*)(uint32_t handle);

// void (): the title's per-frame player transform sync, on its update thread.
constexpr uintptr_t frame_tick_rva = 0x03D816C0;
constexpr code_signature frame_tick_signature = {
    frame_tick_rva, {0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0x35, 0x82, 0x59}};
using frame_tick_fn = void(__fastcall*)();

bool image_checked = false;
bool image_supported = false;
bool ped_lookup_bound = false;
float bind_retry_timer = 0.0f;
std::array<std::atomic<bool>, VICTORY_GAME_FEATURE_COUNT> features{};
frame_tick_fn original_frame_tick = nullptr;

void __fastcall frame_tick_detour() {
    original_frame_tick();
    vehicles_title_tick();
    weapons_title_tick();
}

bool guarded_entity(uint32_t handle, uintptr_t* out) {
    __try {
        *out = title_function<entity_from_handle_fn>(entity_from_handle_rva)(handle);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void log_at(victory_mod_log_level level, const char* format, va_list args) {
    char line[320];
    const int prefix = std::snprintf(line, sizeof(line), "Game: ");
    std::vsnprintf(line + prefix, sizeof(line) - static_cast<size_t>(prefix), format, args);
    host::log(level, line);
}

void bind_world_clock() {
    std::array<uint32_t, 2> clock{};
    if (host::read_memory(image_base + world_hour_rva, clock.data(), sizeof(clock)) && clock[0] < 24 && clock[1] < 60) {
        set_available(VICTORY_GAME_FEATURE_WORLD_CLOCK, true);
        log("world clock bound (%02u:%02u)", clock[0], clock[1]);
    }
}

// Looks for the title image once a second until it is there, then binds every feature once.
void try_bind(float delta) {
    if (image_checked && (!image_supported || is_available(VICTORY_GAME_FEATURE_WORLD_CLOCK))) {
        return;
    }
    bind_retry_timer -= delta;
    if (bind_retry_timer > 0.0f) {
        return;
    }
    bind_retry_timer = 1.0f; // module snapshots are expensive

    if (!image_checked) {
        const uintptr_t candidate = host::title_base();
        if (!candidate) {
            return;
        }
        const size_t size = host::title_size();
        image_checked = true;
        if (size != expected_image_size) {
            warn("unsupported title build (image size %08zX); every game feature is locked", size);
            return;
        }
        image_base = candidate;
        image_supported = true;
        log("title build 6AF783D4 found at %p", reinterpret_cast<void*>(image_base));
        ped_lookup_bound = signature_matches(entity_from_handle_signature);
        set_available(VICTORY_GAME_FEATURE_PLAYER, true);
        set_available(VICTORY_GAME_FEATURE_GOD_MODE, bind_god_mode());
        set_available(VICTORY_GAME_FEATURE_UNLIMITED_AMMO, bind_ammo());
        set_available(VICTORY_GAME_FEATURE_WANTED, bind_wanted());
        set_available(VICTORY_GAME_FEATURE_VEHICLES, bind_vehicles());
        set_available(VICTORY_GAME_FEATURE_WEAPONS, bind_weapons());
        set_available(VICTORY_GAME_FEATURE_WALLET, ped_lookup_bound && bind_wallet());
    }
    if (!is_available(VICTORY_GAME_FEATURE_WORLD_CLOCK)) {
        bind_world_clock(); // the clock only holds a valid time once the title has started it
    }
}

struct sector_row {
    float x;
    float y;
    float z;
    int16_t sector_x;
    int16_t sector_y;
};
static_assert(sizeof(sector_row) == 16);

int VICTORY_MOD_CALL api_available(victory_game_feature feature) {
    return is_available(feature) ? 1 : 0;
}

victory_game_result VICTORY_MOD_CALL api_player_position(victory_vec3* out) {
    if (!out) {
        return VICTORY_GAME_INVALID_ARGUMENT;
    }
    if (!image_supported) {
        return VICTORY_GAME_UNAVAILABLE;
    }
    uintptr_t entity = 0;
    uintptr_t controller = 0;
    world_position position{};
    if (!local_player_body(&entity, &controller) || !read_matrix_world(entity + entity_matrix_offset, &position)) {
        return VICTORY_GAME_NO_PLAYER;
    }
    *out = {position.x, position.y, position.z};
    return VICTORY_GAME_OK;
}

victory_game_result VICTORY_MOD_CALL api_waypoint(victory_vec3* out) {
    if (!out) {
        return VICTORY_GAME_INVALID_ARGUMENT;
    }
    if (!image_supported) {
        return VICTORY_GAME_UNAVAILABLE;
    }
    std::array<float, 3> waypoint{};
    if (!host::read_memory(image_base + waypoint_rva, waypoint.data(), sizeof(waypoint))) {
        return VICTORY_GAME_FAILED;
    }
    if (waypoint[0] == 0.0f && waypoint[1] == 0.0f) {
        return VICTORY_GAME_NO_WAYPOINT;
    }
    *out = {waypoint[0], waypoint[1], waypoint[2]};
    return VICTORY_GAME_OK;
}

victory_game_result VICTORY_MOD_CALL api_teleport_player(const victory_vec3* position) {
    if (!position) {
        return VICTORY_GAME_INVALID_ARGUMENT;
    }
    if (!image_supported) {
        return VICTORY_GAME_UNAVAILABLE;
    }
    uintptr_t entity = 0;
    uintptr_t controller = 0;
    if (!local_player_body(&entity, &controller)) {
        return VICTORY_GAME_NO_PLAYER;
    }
    world_position entity_world{};
    world_position controller_world{};
    std::array<float, 3> capsule{};
    if (!read_matrix_world(entity + entity_matrix_offset, &entity_world) ||
        !read_matrix_world(controller + controller_matrix_offset, &controller_world) ||
        !host::read_memory(controller + controller_capsule_offset, capsule.data(), sizeof(capsule))) {
        return VICTORY_GAME_FAILED;
    }
    // On foot the controller and capsule sit on the entity; anything else (vehicle, scripted
    // animation, cutscene) has another owner of the position, so leave it alone.
    const auto distance_2d = [](float ax, float ay, float bx, float by) {
        return std::sqrt((ax - bx) * (ax - bx) + (ay - by) * (ay - by));
    };
    if (!(distance_2d(entity_world.x, entity_world.y, controller_world.x, controller_world.y) <= 1.0f &&
          distance_2d(entity_world.x, entity_world.y, capsule[0], capsule[1]) <= 1.0f)) {
        return VICTORY_GAME_NOT_ON_FOOT;
    }

    if (!std::isfinite(position->x) || !std::isfinite(position->y) || !std::isfinite(position->z)) {
        return VICTORY_GAME_OUT_OF_WORLD;
    }
    const float sector_x = std::round(position->x / sector_size);
    const float sector_y = std::round(position->y / sector_size);
    if (sector_x < INT16_MIN || sector_x > INT16_MAX || sector_y < INT16_MIN || sector_y > INT16_MAX) {
        return VICTORY_GAME_OUT_OF_WORLD;
    }
    const sector_row row = {
        position->x - static_cast<float>(sector_x) * sector_size,
        position->y - static_cast<float>(sector_y) * sector_size,
        position->z,
        static_cast<int16_t>(sector_x),
        static_cast<int16_t>(sector_y),
    };
    const std::array<float, 3> capsule_target = {position->x, position->y, position->z + (capsule[2] - entity_world.z)};
    if (!std::isfinite(capsule_target[2])) {
        return VICTORY_GAME_FAILED;
    }
    const std::array<teleport::teleport_write, 3> steps = {{
        {entity + entity_position_offset, &row, sizeof(row)},
        {controller + controller_position_offset, &row, sizeof(row)},
        {controller + controller_capsule_offset, capsule_target.data(), sizeof(capsule_target)},
    }};
    const auto result=teleport::write_teleport_positions(steps, host::read_memory, host::write_memory);
    if (result!=VICTORY_GAME_OK) return result;
    log("teleport (%.2f, %.2f, %.2f) -> (%.2f, %.2f, %.2f)", entity_world.x, entity_world.y, entity_world.z,
        position->x, position->y, position->z);
    return VICTORY_GAME_OK;
}

victory_game_result VICTORY_MOD_CALL api_world_time(uint32_t* hour, uint32_t* minute) {
    if (!is_available(VICTORY_GAME_FEATURE_WORLD_CLOCK)) {
        return VICTORY_GAME_UNAVAILABLE;
    }
    std::array<uint32_t, 2> clock{};
    if (!host::read_memory(image_base + world_hour_rva, clock.data(), sizeof(clock))) {
        return VICTORY_GAME_FAILED;
    }
    if (hour) {
        *hour = clock[0];
    }
    if (minute) {
        *minute = clock[1];
    }
    return VICTORY_GAME_OK;
}

victory_game_result VICTORY_MOD_CALL api_set_world_time(uint32_t hour, uint32_t minute) {
    if (hour >= 24 || minute >= 60) {
        return VICTORY_GAME_INVALID_ARGUMENT;
    }
    if (!is_available(VICTORY_GAME_FEATURE_WORLD_CLOCK)) {
        return VICTORY_GAME_UNAVAILABLE;
    }
    const std::array<uint32_t, 2> values = {hour, minute};
    return host::write_memory(image_base + world_hour_rva, values.data(), sizeof(values)) ? VICTORY_GAME_OK
                                                                                           : VICTORY_GAME_FAILED;
}

const victory_game_api game_api = {
    sizeof(victory_game_api),
    api_available,
    api_player_position,
    api_waypoint,
    api_teleport_player,
    api_world_time,
    api_set_world_time,
    api_wallet,
    api_add_cash,
    api_set_god_mode,
    api_god_mode,
    api_god_mode_counters,
    api_set_unlimited_ammo,
    api_unlimited_ammo,
    api_unlimited_ammo_counters,
    api_set_wanted_mode,
    api_wanted_mode,
    api_wanted_status,
    api_weapon_count,
    api_weapon_info,
    api_give_weapon,
    api_give_weapon_result,
    api_weapon_equipped,
    api_vehicle_model_count,
    api_vehicle_model_info,
    api_spawn_vehicle,
    api_spawn_vehicle_result,
    api_set_jam_guns,
    api_jam_guns,
    api_jam_guns_counters,
    api_find_item,
    api_focus_lock_state,
    api_set_focus_lock,
    api_item_count,
    api_item_info,
    api_add_bank,
    api_add_stash,
    api_give_item,
    api_give_item_result,
};

} // namespace

bool signature_matches(const code_signature& signature) {
    std::array<uint8_t, 12> actual{};
    return image_base && host::read_memory(image_base + signature.rva, actual.data(), actual.size()) &&
           actual == signature.bytes;
}

bool hook(uintptr_t rva, void* detour, void** original) {
    return host::install_hook(reinterpret_cast<void*>(image_base + rva), detour, original);
}

void log(const char* format, ...) {
    va_list args;
    va_start(args, format);
    log_at(VICTORY_MOD_LOG_INFO, format, args);
    va_end(args);
}

void warn(const char* format, ...) {
    va_list args;
    va_start(args, format);
    log_at(VICTORY_MOD_LOG_WARNING, format, args);
    va_end(args);
}

void set_available(victory_game_feature feature, bool available) {
    features[static_cast<size_t>(feature)].store(available, std::memory_order_relaxed);
}

bool is_available(victory_game_feature feature) {
    return static_cast<size_t>(feature) < features.size() &&
           features[static_cast<size_t>(feature)].load(std::memory_order_relaxed);
}

uintptr_t local_player_entity() {
    uintptr_t entity = 0;
    if (!image_supported || !read(image_base + local_player_info_rva, &entity)) {
        return 0;
    }
    return entity;
}

uintptr_t local_player_ped() {
    const uintptr_t info = local_player_entity();
    uint32_t handle = 0;
    if (!ped_lookup_bound || !info || !read(info + player_ped_handle_offset, &handle) || !handle) {
        return 0;
    }
    uintptr_t ped = 0;
    if (!guarded_entity(handle, &ped)) {
        return 0;
    }
    return ped;
}

bool is_local_player(uintptr_t entity) {
    if (!entity) {
        return false;
    }
    const uintptr_t player = *reinterpret_cast<const uintptr_t*>(image_base + local_player_info_rva);
    if (!player) {
        return false;
    }
    if (entity == player) {
        return true;
    }
    const uint32_t player_handle = *reinterpret_cast<const uint32_t*>(player + player_ped_handle_offset);
    return player_handle != 0 && *reinterpret_cast<const uint32_t*>(entity + player_ped_handle_offset) == player_handle;
}

bool read_matrix_world(uintptr_t matrix, world_position* out) {
    std::array<float, 16> m{};
    if (!host::read_memory(matrix, m.data(), sizeof(m))) {
        return false;
    }
    for (int row = 0; row < 3; ++row) {
        const float* r = &m[static_cast<size_t>(row) * 4];
        const float length = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
        if (!(length > 0.95f && length < 1.05f)) {
            return false;
        }
    }
    int16_t sectors[2]{};
    std::memcpy(sectors, &m[15], sizeof(sectors));
    out->x = m[12] + static_cast<float>(sectors[0]) * sector_size;
    out->y = m[13] + static_cast<float>(sectors[1]) * sector_size;
    out->z = m[14];
    return true;
}

bool local_player_body(uintptr_t* entity, uintptr_t* controller) {
    *entity = local_player_entity();
    return *entity && read(*entity + entity_controller_offset, controller) && *controller;
}

bool ensure_title_tick() {
    if (original_frame_tick) {
        return true;
    }
    return signature_matches(frame_tick_signature) &&
           hook(frame_tick_rva, reinterpret_cast<void*>(&frame_tick_detour), reinterpret_cast<void**>(&original_frame_tick));
}

void frame(float delta_seconds) {
    try_bind(delta_seconds);
    if (!image_supported) {
        return;
    }
    ammo_frame(delta_seconds);
    weapons_frame(delta_seconds);
    vehicles_frame(delta_seconds);
}

const victory_game_api* api() {
    return &game_api;
}

} // namespace game
