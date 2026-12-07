// Shared by the game bindings. Everything here is tied to title build 6AF783D4; see
// docs/build-6AF783D4.md for how each address was found.
#pragma once

#include "../host.h"

#include <Windows.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace game {

// Base of the mapped title image; 0 until a supported image was found.
extern uintptr_t image_base;
constexpr size_t expected_image_size = 0x0B06D000;

// First bytes of a title function, read from the title executable. RIP-relative displacements are
// position independent, so they match in memory. Nothing is called or hooked unless they match.
struct code_signature {
    uintptr_t rva;
    std::array<uint8_t, 12> bytes;
};
int VICTORY_MOD_CALL api_focus_lock_state();
int VICTORY_MOD_CALL api_set_focus_lock(int enabled);
bool signature_matches(const code_signature& signature);

template <size_t N>
bool signatures_match(const std::array<code_signature, N>& signatures, uintptr_t* mismatch_rva) {
    for (const auto& signature : signatures) {
        if (!signature_matches(signature)) {
            *mismatch_rva = signature.rva;
            return false;
        }
    }
    return true;
}

template <typename T>
T title_function(uintptr_t rva) {
    return reinterpret_cast<T>(image_base + rva);
}

template <typename T>
bool read(uintptr_t address, T* out) {
    return host::read_memory(address, out, sizeof(T));
}

bool hook(uintptr_t rva, void* detour, void** original);
void log(const char* format, ...);
void warn(const char* format, ...);

void set_available(victory_game_feature feature, bool available);
bool is_available(victory_game_feature feature);

// The local player. The object the title keeps at local_player_info_rva is the player's info
// object and physical entity; its +0x9C holds the player ped's entity handle.
constexpr uintptr_t local_player_info_rva = 0x0AB56E38;
constexpr uintptr_t player_ped_handle_offset = 0x9C;
constexpr uintptr_t entity_matrix_offset = 0x40;

uintptr_t local_player_entity(); // guarded read; 0 when there is none
uintptr_t local_player_ped();    // the ped object the handle resolves to; 0 when unknown
// For hooks: unguarded reads, so call it inside a __try. Matches the entity or its ped handle.
bool is_local_player(uintptr_t entity);

struct world_position {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};
// Reads a sector-encoded matrix (rotation rows must be unit length) and returns its world position.
bool read_matrix_world(uintptr_t matrix, world_position* out);
bool local_player_body(uintptr_t* entity, uintptr_t* controller);

// Work that must run on the title's update thread hangs off one hook on its per-frame tick.
bool ensure_title_tick();

// One per feature file. bind_* runs once, when a supported image is found.
bool bind_wallet();
bool bind_god_mode();
bool bind_ammo();
bool bind_wanted();
bool bind_weapons();
bool bind_vehicles();
void ammo_frame(float delta);
void weapons_frame(float delta);
void vehicles_frame(float delta);
void weapons_title_tick();
void vehicles_title_tick();

victory_game_result VICTORY_MOD_CALL api_wallet(victory_wallet* out);
victory_game_result VICTORY_MOD_CALL api_add_cash(int64_t amount, int64_t* before, int64_t* after);
victory_game_result VICTORY_MOD_CALL api_add_bank(int64_t amount, int64_t* before, int64_t* after);
victory_game_result VICTORY_MOD_CALL api_add_stash(int64_t amount, int64_t* before, int64_t* after);

victory_game_result VICTORY_MOD_CALL api_set_god_mode(int enabled);
int VICTORY_MOD_CALL api_god_mode();
void VICTORY_MOD_CALL api_god_mode_counters(victory_counters* out);

victory_game_result VICTORY_MOD_CALL api_set_unlimited_ammo(int enabled);
int VICTORY_MOD_CALL api_unlimited_ammo();
void VICTORY_MOD_CALL api_unlimited_ammo_counters(victory_counters* out);
victory_game_result VICTORY_MOD_CALL api_set_jam_guns(int enabled);
int VICTORY_MOD_CALL api_jam_guns();
void VICTORY_MOD_CALL api_jam_guns_counters(victory_counters* out);

victory_game_result VICTORY_MOD_CALL api_set_wanted_mode(victory_wanted_mode mode);
victory_wanted_mode VICTORY_MOD_CALL api_wanted_mode();
victory_game_result VICTORY_MOD_CALL api_wanted_status(victory_wanted_status* out);

uint32_t VICTORY_MOD_CALL api_weapon_count();
victory_game_result VICTORY_MOD_CALL api_weapon_info(uint32_t index, victory_weapon_info* out);
victory_game_result VICTORY_MOD_CALL api_give_weapon(uint32_t type, uint32_t rounds);
victory_game_result VICTORY_MOD_CALL api_give_weapon_result(uint32_t* type);
victory_game_result VICTORY_MOD_CALL api_find_item(const char* name, uint32_t* type);
uint32_t VICTORY_MOD_CALL api_item_count();
victory_game_result VICTORY_MOD_CALL api_item_info(uint32_t index, victory_weapon_info* out);
victory_game_result VICTORY_MOD_CALL api_give_item(uint32_t type, uint32_t count);
victory_game_result VICTORY_MOD_CALL api_give_item_result(uint32_t* type);
int VICTORY_MOD_CALL api_weapon_equipped(uint32_t type);

uint32_t VICTORY_MOD_CALL api_vehicle_model_count();
victory_game_result VICTORY_MOD_CALL api_vehicle_model_info(uint32_t index, victory_vehicle_model* out);
victory_game_result VICTORY_MOD_CALL api_spawn_vehicle(uint32_t model_id);
victory_game_result VICTORY_MOD_CALL api_spawn_vehicle_result(uint32_t* model_id);

} // namespace game
