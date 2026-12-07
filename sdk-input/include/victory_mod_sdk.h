#ifndef VICTORY_MOD_SDK_H
#define VICTORY_MOD_SDK_H

#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#define VICTORY_MOD_CALL __cdecl
#ifdef __cplusplus
#define VICTORY_MOD_EXPORT extern "C" __declspec(dllexport)
#else
#define VICTORY_MOD_EXPORT __declspec(dllexport)
#endif
#else
#define VICTORY_MOD_CALL
#define VICTORY_MOD_EXPORT
#endif

#define VICTORY_MOD_SDK_ABI_VERSION 1u

#ifdef __cplusplus
extern "C" {
#endif

typedef enum victory_mod_log_level {
    VICTORY_MOD_LOG_INFO = 0,
    VICTORY_MOD_LOG_WARNING = 1,
    VICTORY_MOD_LOG_ERROR = 2
} victory_mod_log_level;

typedef struct victory_mod_frame {
    uint32_t struct_size;
    uint32_t width;
    uint32_t height;
    float delta_seconds;

    /* Color is packed as 0xRRGGBBAA. Valid only during on_frame. */
    void(VICTORY_MOD_CALL* draw_text)(float x, float y, float size, uint32_t color, const char* utf8_text);
    void(VICTORY_MOD_CALL* measure_text)(float size, const char* utf8_text, float* width, float* height);

    /* Windows virtual-key input. Added append-only; check struct_size before use. */
    int(VICTORY_MOD_CALL* key_down)(uint32_t virtual_key);
    int(VICTORY_MOD_CALL* key_pressed)(uint32_t virtual_key);

    /* Filled rectangle, color 0xRRGGBBAA. Added append-only; check struct_size before use. */
    void(VICTORY_MOD_CALL* draw_rect)(float x, float y, float width, float height, uint32_t color);
} victory_mod_frame;

/* ---------------------------------------------------------------------------
 * Game API: what the SDK knows how to do in the title. Mods call these and never
 * touch title addresses themselves. Every feature is bound to one title build,
 * signature-checked, and reports VICTORY_GAME_UNAVAILABLE when its code does not
 * match. Call them from on_frame.
 * ------------------------------------------------------------------------- */

typedef enum victory_game_result {
    VICTORY_GAME_OK = 0,
    VICTORY_GAME_PENDING = 1,          /* queued: runs on the title's next update */
    VICTORY_GAME_IDLE = 2,             /* nothing was asked yet */
    VICTORY_GAME_UNAVAILABLE = 3,      /* not bound on this title build, or disabled after a fault */
    VICTORY_GAME_NO_PLAYER = 4,        /* no local player yet (still loading) */
    VICTORY_GAME_NOT_READY = 5,        /* the title has not set this up yet: try again shortly */
    VICTORY_GAME_INVALID_ARGUMENT = 6,
    VICTORY_GAME_FAULT = 7,            /* title code faulted; the fault was caught */
    VICTORY_GAME_FAILED = 8,           /* validation or a memory write failed: nothing was changed */
    VICTORY_GAME_REFUSED = 9,          /* the title declined */
    VICTORY_GAME_NO_WAYPOINT = 10,     /* no waypoint was ever placed on the map */
    VICTORY_GAME_NOT_ON_FOOT = 11,     /* vehicle, scripted animation or cutscene */
    VICTORY_GAME_OUT_OF_WORLD = 12,
    VICTORY_GAME_NO_CASH_ITEM = 13,    /* the player holds no cash item (cash is $0) */
    VICTORY_GAME_AT_LIMIT = 14,
    VICTORY_GAME_NO_SPACE = 15,        /* the spot is taken */
    VICTORY_GAME_PARTIAL = 16          /* a teleport write failed and rollback could not be confirmed */
} victory_game_result;

typedef enum victory_game_feature {
    VICTORY_GAME_FEATURE_PLAYER = 0,      /* player_position, waypoint, teleport_player */
    VICTORY_GAME_FEATURE_WORLD_CLOCK = 1,
    VICTORY_GAME_FEATURE_WALLET = 2,
    VICTORY_GAME_FEATURE_GOD_MODE = 3,
    VICTORY_GAME_FEATURE_UNLIMITED_AMMO = 4,
    VICTORY_GAME_FEATURE_WANTED = 5,
    VICTORY_GAME_FEATURE_WEAPONS = 6,
    VICTORY_GAME_FEATURE_VEHICLES = 7,
    VICTORY_GAME_FEATURE_COUNT = 8
} victory_game_feature;

/* World position in metres. */
typedef struct victory_vec3 {
    float x;
    float y;
    float z;
} victory_vec3;

typedef struct victory_wallet {
    int64_t cash;
    int64_t bank;     /* what the HUD shows as the bank */
    int64_t accounts; /* the other account currencies; usually 0 */
} victory_wallet;

/* How often a switch acted, out of the calls it looked at while on. */
typedef struct victory_counters {
    uint32_t acted;
    uint32_t seen;
} victory_counters;

typedef enum victory_wanted_mode {
    VICTORY_WANTED_NORMAL = 0,
    /* Police who see the player still respond, but never learn their face or clothes. It cannot
     * make them forget what they already know: see police_engaged in victory_wanted_status. */
    VICTORY_WANTED_HIDE_IDENTITY = 1,
    /* The player's crimes are not filed and a running chase is ended. */
    VICTORY_WANTED_NEVER = 2
} victory_wanted_mode;

typedef struct victory_wanted_status {
    int32_t level;            /* 0 to 6 */
    int32_t score;
    int32_t police_engaged;   /* 1 while the police are after the player or know them where they stand */
    uint32_t crimes_dropped;  /* since the mode was last set */
    uint32_t chases_ended;
    uint32_t identity_wipes;
} victory_wanted_status;

typedef struct victory_weapon_info {
    uint32_t type;  /* item type hash: the id give_weapon and weapon_equipped take */
    char name[64];  /* UTF-8, in the game's language */
} victory_weapon_info;

typedef struct victory_vehicle_model {
    uint32_t model_id;   /* the id spawn_vehicle takes */
    uint32_t name_hash;  /* joaat of the model name */
} victory_vehicle_model;

typedef struct victory_game_api {
    uint32_t struct_size;

    /* 1 when the feature's code matched this title build. Features lock one by one. */
    int(VICTORY_MOD_CALL* available)(victory_game_feature feature);

    /* Player. waypoint returns the ground height under the waypoint as z. teleport_player moves
     * the player on foot to a world position; the title streams the destination in. */
    victory_game_result(VICTORY_MOD_CALL* player_position)(victory_vec3* out);
    victory_game_result(VICTORY_MOD_CALL* waypoint)(victory_vec3* out);
    victory_game_result(VICTORY_MOD_CALL* teleport_player)(const victory_vec3* position);

    /* World clock, 24-hour. */
    victory_game_result(VICTORY_MOD_CALL* world_time)(uint32_t* hour, uint32_t* minute);
    victory_game_result(VICTORY_MOD_CALL* set_world_time)(uint32_t hour, uint32_t minute);

    /* Wallet. add_cash adds to the player's cash item; before and after may be null. */
    victory_game_result(VICTORY_MOD_CALL* wallet)(victory_wallet* out);
    victory_game_result(VICTORY_MOD_CALL* add_cash)(int64_t amount, int64_t* before, int64_t* after);

    /* God mode: the local player takes no damage. Counters: hits blocked / damage events seen. */
    victory_game_result(VICTORY_MOD_CALL* set_god_mode)(int enabled);
    int(VICTORY_MOD_CALL* god_mode)(void);
    void(VICTORY_MOD_CALL* god_mode_counters)(victory_counters* out);

    /* Unlimited ammo: the local player's own weapons stop counting down, clip and reserve.
     * Counters: writes held / ammo writes seen. */
    victory_game_result(VICTORY_MOD_CALL* set_unlimited_ammo)(int enabled);
    int(VICTORY_MOD_CALL* unlimited_ammo)(void);
    void(VICTORY_MOD_CALL* unlimited_ammo_counters)(victory_counters* out);

    /* Wanted level. */
    victory_game_result(VICTORY_MOD_CALL* set_wanted_mode)(victory_wanted_mode mode);
    victory_wanted_mode(VICTORY_MOD_CALL* wanted_mode)(void);
    victory_game_result(VICTORY_MOD_CALL* wanted_status)(victory_wanted_status* out);

    /* Weapons. The list is read from the title once in game (weapon_count is 0 until then),
     * sorted by name. give_weapon returns VICTORY_GAME_PENDING and runs on the title's next
     * update; give_weapon_result then reports that give (type may be null). weapon_equipped:
     * 1 equipped, 0 in the inventory only or absent, -1 unknown. */
    uint32_t(VICTORY_MOD_CALL* weapon_count)(void);
    victory_game_result(VICTORY_MOD_CALL* weapon_info)(uint32_t index, victory_weapon_info* out);
    victory_game_result(VICTORY_MOD_CALL* give_weapon)(uint32_t type, uint32_t rounds);
    victory_game_result(VICTORY_MOD_CALL* give_weapon_result)(uint32_t* type);
    int(VICTORY_MOD_CALL* weapon_equipped)(uint32_t type);

    /* Vehicles (experimental; unavailable while spawning is being fixed). Only the models the
     * title recently placed as parked cars can be spawned. Poll spawn_vehicle_result to take the
     * terminal result before submitting another spawn. */
    uint32_t(VICTORY_MOD_CALL* vehicle_model_count)(void);
    victory_game_result(VICTORY_MOD_CALL* vehicle_model_info)(uint32_t index, victory_vehicle_model* out);
    victory_game_result(VICTORY_MOD_CALL* spawn_vehicle)(uint32_t model_id);
    victory_game_result(VICTORY_MOD_CALL* spawn_vehicle_result)(uint32_t* model_id);

    /* Jam their guns: every weapon that is not the local player's runs dry with its next shot,
     * and a reload puts nothing in. It holds for the whole world, with no range, and only while
     * it is on: allies in a mission lose their guns too, which may stall a scripted shootout.
     * A weapon with no known holder (on the ground, being given, mounted) is left alone. It rides on the unlimited ammo hooks (VICTORY_GAME_FEATURE_UNLIMITED_AMMO).
     * Counters: writes emptied / ammo writes seen. Added after the first hosts shipped: check
     * VICTORY_GAME_API_HAS(game, jam_guns_counters) before calling these three. */
    victory_game_result(VICTORY_MOD_CALL* set_jam_guns)(int enabled);
    int(VICTORY_MOD_CALL* jam_guns)(void);
    void(VICTORY_MOD_CALL* jam_guns_counters)(victory_counters* out);
    /* Resolve a non-weapon database display name. One small batch is inspected per call.
     * OK returns its item type. PENDING means the scan has more records. */
    victory_game_result(VICTORY_MOD_CALL* find_item)(const char* name, uint32_t* type);
    /* -1 if unavailable, 0 if off, 1 if drain is blocked. */
    int(VICTORY_MOD_CALL* focus_lock_state)(void);
    int(VICTORY_MOD_CALL* set_focus_lock)(int enabled);
    /* Non-weapon items read from the title once in game, sorted by name. */
    uint32_t(VICTORY_MOD_CALL* item_count)(void);
    victory_game_result(VICTORY_MOD_CALL* item_info)(uint32_t index, victory_weapon_info* out);
    victory_game_result(VICTORY_MOD_CALL* add_bank)(int64_t amount, int64_t* before, int64_t* after);
    victory_game_result(VICTORY_MOD_CALL* add_stash)(int64_t amount, int64_t* before, int64_t* after);
    /* Grant a non-weapon inventory item by type hash on the title's next update. */
    victory_game_result(VICTORY_MOD_CALL* give_item)(uint32_t type, uint32_t count);
    victory_game_result(VICTORY_MOD_CALL* give_item_result)(uint32_t* type);
} victory_game_api;

/* 1 when the host's game API is new enough to have this member (members are added at the end). */
#define VICTORY_GAME_API_HAS(api, member)     ((api) && (api)->struct_size >= offsetof(victory_game_api, member) + sizeof((api)->member))

/* ---------------------------------------------------------------------------
 * Menu API: the SDK's own in-game menu (F5). A mod adds rows and is called back
 * when the player runs or changes one; the SDK draws the panel and handles the
 * keys (Up/Down select, Left/Right change, Shift for a large step, Enter run).
 * Rows belong to the mod that adds them and go away when it unloads.
 * ------------------------------------------------------------------------- */

typedef enum victory_menu_tone {
    VICTORY_MENU_INFO = 0,
    VICTORY_MENU_GOOD = 1,
    VICTORY_MENU_BAD = 2
} victory_menu_tone;

/* Every callback gets the row's user pointer and runs during the frame, like on_frame. All but
 * label may be null. Strings are copied when the row is added. */
typedef struct victory_menu_item {
    uint32_t struct_size;
    const char* label;
    const char* description; /* shown under the rows while this row is selected */
    void* user;
    /* Enter. */
    void(VICTORY_MOD_CALL* on_activate)(void* user);
    /* Left/Right: direction is -1 or +1, large is 1 while Shift is held, repeat is 1 when the
     * step comes from holding the key rather than from a fresh press. */
    void(VICTORY_MOD_CALL* on_adjust)(void* user, int direction, int large, int repeat);
    /* The right-aligned value text, asked every frame while the menu is open. */
    void(VICTORY_MOD_CALL* value)(void* user, char* utf8_out, size_t size);
    /* A description that changes with the row's state; null or an empty result uses description. */
    const char*(VICTORY_MOD_CALL* describe)(void* user);
    /* 0 hides the row. */
    int(VICTORY_MOD_CALL* visible)(void* user);
    /* Optional tab strip. Storage remains valid until the mod unloads. */
    const char* const* tab_names;
    uint32_t tab_count;
    const int* active_tab;
    /* Stable shortcut id, copied when the row is added. Null keeps it unbindable. */
    const char* binding_id;
} victory_menu_item;

typedef struct victory_menu_api {
    uint32_t struct_size;

    /* Adds a row. Call it from on_load. Returns 0 when the row was refused. */
    int(VICTORY_MOD_CALL* add_item)(const victory_menu_item* item);
    /* Adds a line under the menu title (a balance, a position), asked every frame while the menu
     * is open. An empty text hides the line. */
    int(VICTORY_MOD_CALL* add_info)(void(VICTORY_MOD_CALL* text)(void* user, char* utf8_out, size_t size), void* user);
    /* The status line at the bottom of the menu; also written to the log. */
    void(VICTORY_MOD_CALL* set_status)(victory_menu_tone tone, const char* utf8_text);
    /* A line at the top left of the screen for a few seconds, menu open or not. */
    void(VICTORY_MOD_CALL* notify)(victory_menu_tone tone, const char* utf8_text);
    int(VICTORY_MOD_CALL* is_open)(void);
    const char*(VICTORY_MOD_CALL* translate)(const char* text);
    void(VICTORY_MOD_CALL* add_settings)(const int* active_page, int settings_page);
    int(VICTORY_MOD_CALL* spam_protection_enabled)(void);
} victory_menu_api;

typedef struct victory_mod_host_api {
    uint32_t struct_size;
    uint32_t abi_version;

    void(VICTORY_MOD_CALL* log)(victory_mod_log_level level, const char* message);

    /* The mapped title image, currently named victory-image-*.dll by VIctory. */
    uintptr_t(VICTORY_MOD_CALL* title_base)(void);
    size_t(VICTORY_MOD_CALL* title_size)(void);

    /* Pattern bytes are compared where mask contains 'x'; '?' is a wildcard. */
    uintptr_t(VICTORY_MOD_CALL* scan_title)(const uint8_t* pattern, const char* mask);

    /* Creates and enables a detour from a host-dispatched mod callback.
     * A mod that installs a detour is replaced on game restart. */
    int(VICTORY_MOD_CALL* install_hook)(void* target, void* detour, void** original);

    /* Copies memory only when the complete source range is readable. */
    int(VICTORY_MOD_CALL* read_memory)(uintptr_t address, void* output, size_t size);

    /* Writes only to data pages that are already writable; never changes protection. */
    int(VICTORY_MOD_CALL* write_memory)(uintptr_t address, const void* data, size_t size);

    /* The game and menu APIs above. Added append-only; check struct_size before use
     * (victory_mod_game and victory_mod_menu do). */
    const victory_game_api*(VICTORY_MOD_CALL* game)(void);
    const victory_menu_api*(VICTORY_MOD_CALL* menu)(void);
} victory_mod_host_api;

/* The menu API, or NULL when the host is older than the header the mod was built with. */
static inline const victory_menu_api* victory_mod_menu(const victory_mod_host_api* host) {
    if (!host || host->struct_size < offsetof(victory_mod_host_api, menu) + sizeof(host->menu) || !host->menu) {
        return NULL;
    }
    return host->menu();
}

/* The game API, or NULL when the host is older than the header the mod was built with. */
static inline const victory_game_api* victory_mod_game(const victory_mod_host_api* host) {
    if (!host || host->struct_size < offsetof(victory_mod_host_api, game) + sizeof(host->game) || !host->game) {
        return NULL;
    }
    return host->game();
}

typedef struct victory_mod_descriptor {
    uint32_t struct_size;
    uint32_t abi_version;
    const char* name;
    const char* version;
    void(VICTORY_MOD_CALL* on_load)(const victory_mod_host_api* host);
    void(VICTORY_MOD_CALL* on_frame)(const victory_mod_frame* frame);
    /* Stop all work belonging to this module before returning. The host
     * retains the loaded image when no unload callback is provided. */
    void(VICTORY_MOD_CALL* on_unload)(void);
} victory_mod_descriptor;

typedef const victory_mod_descriptor*(VICTORY_MOD_CALL* victory_mod_query_fn)(void);

/* Every mod DLL exports this exact function. */
VICTORY_MOD_EXPORT const victory_mod_descriptor* VICTORY_MOD_CALL victory_mod_query(void);

#ifdef __cplusplus
}
#endif

#endif
