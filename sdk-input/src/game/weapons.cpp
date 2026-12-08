// Weapons: the list of every weapon the title defines, and giving one to the player.
//
// Weapons are inventory items (kind E68A4A98). The title gives NPCs weapons through loadouts:
// give_loadout(&out, entity, loadout id, reason, 0, 0, callback, callback, callback) looks the
// loadout up (0x1411CF810: record {u32 id, entry pointers at +0x08, u16 count at +0x10}) and lets
// each entry add an item to an inventory transaction. A plain item entry (vtable below, 0x30 bytes)
// names an item preset at +0x1C and the rounds of ammunition at +0x24. The player gets a one-entry
// loadout of our own: the lookup hook returns it for our own id, and the gate 0x1404DD0A0, which
// refuses the player's inventory (state C0000003 is not an AI one), is forced open for the
// duration of our own call only. Runs on the frame tick, on the title thread.
#include "game.h"
#include "../../../cheat-source/src/weapon_catalog_names.h"
#include <string>
#include <string_view>
#include <vector>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace game {
namespace {

constexpr uintptr_t give_loadout_rva = 0x004DD290;
constexpr uintptr_t get_inventory_rva = 0x004DD470;
constexpr uintptr_t add_weapon_rva = 0x02EE4C60;
constexpr uintptr_t invalid_transaction_rva = 0x0AB3CD80;
constexpr uintptr_t loadout_gate_rva = 0x004DD0A0;
constexpr uintptr_t loadout_lookup_rva = 0x011CF810;
constexpr uintptr_t loadout_item_entry_vtable_rva = 0x063951D0;
constexpr uint32_t weapon_give_reason = 0x3B8F078A; // the reason the title's own pickups use
constexpr uint32_t weapon_inventory_reason = 0xE5191663;
constexpr uint32_t weapon_slot_none = 0xA1212100;
constexpr uint32_t weapon_loadout_id = 0xC0FFEE01;  // not a title loadout id

// The weapon list is read from the title at runtime, in the game's language:
// - Item definitions: db = *(image+0xABB75A0); db+0x58 -> entries of 0x68 bytes sorted by type,
//   db+0x60 u16 count; entry+0x10 item type hash, entry+0x18 item kind (E68A4A98 = weapon).
// - Item presets: table = *(image+0xAAE38B8); +0x14 u32 count, +0x18 -> u32 offsets from
//   *(image+0xAB83EC0); preset+0x20 its hash, preset+0x28 -> weapon descriptor (+0x20 item type).
// - Display names are keyed by the item type: text_find 0x140C3F5D0(&context, hash, out) takes
//   the text lock and returns a text value (an invalid context selects the current language).
//   Value vtable 0x6501A20: +0x08 -> UTF-8; vtable 0x6501A60: +0x10 -> forms, first form +0x00.
constexpr uintptr_t item_database_rva = 0x0ABB75A0;
constexpr uintptr_t item_preset_table_rva = 0x0AAE38B8;
constexpr uintptr_t metadata_heap_rva = 0x0AB83EC0;
constexpr uintptr_t text_find_rva = 0x00C3F5D0;
constexpr uintptr_t text_value_vtable_rva = 0x06501A20;
constexpr uintptr_t text_forms_vtable_rva = 0x06501A60;
constexpr uint32_t weapon_item_kind = 0xE68A4A98;
constexpr size_t item_entry_size = 0x68;
// Placeholder items of the weapon kind that have no model, stats or wheel icon.
constexpr std::array<uint32_t, 4> placeholder_weapon_types = {0xA13BCF8E, 0xE33BF980, 0x7F0243FE, 0x5595784F};

// The player's equipment (weapon component, ped component slot 0x4B; lookup 0x144F3A1D0): at
// +0x1410, +0x78 entry pointers and +0x88 an 18-byte map slot -> entry index (0xFF empty); each
// entry's +0x28 is the item type. The title carries 2 weapons per category (handguns, long guns);
// a weapon given beyond that lands in the inventory without being equipped.
constexpr uintptr_t component_count_rva = 0x0ABBEECC;
constexpr uintptr_t component_index_rva = 0x0ABBEED8;
constexpr uintptr_t component_arrays_rva = 0x0ABBEEE8;
constexpr uint32_t weapon_component_slot = 0x4B;

constexpr std::array<code_signature, 4> signatures = {{
    {text_find_rva, {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x28, 0x4C, 0x8D, 0x35}},
    {give_loadout_rva, {0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x53}},
    {loadout_gate_rva, {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0x01, 0x48, 0x89, 0xCF}},
    {loadout_lookup_rva, {0x56, 0x57, 0x48, 0x83, 0xEC, 0x38, 0x85, 0xC9, 0x74, 0x53, 0x48, 0x8D}},
}};

using give_loadout_fn = uintptr_t(__fastcall*)(uint32_t* out, uintptr_t entity, uint32_t loadout, uint32_t reason,
    uint8_t flag5, uint8_t flag6, void* callback7, void* callback8, void* callback9);
using get_inventory_fn = uintptr_t(__fastcall*)(uint32_t entity_id);
using add_weapon_fn = void(__fastcall*)(uintptr_t inventory_query, uint32_t* transaction, const void* request, void* callback);
using loadout_gate_fn = uint8_t(__fastcall*)(uintptr_t owner);
using loadout_lookup_fn = uintptr_t(__fastcall*)(uint32_t id);
using text_find_fn = uintptr_t(__fastcall*)(uint64_t* context, uint32_t hash, void* out);

struct catalog_weapon {
    uint32_t type;
    uint32_t preset;
    char name[64]; // UTF-8, the game's language
    const char* name_source=nullptr;
};
using catalog = std::array<catalog_weapon, 192>;

catalog weapon_catalog{};
std::atomic<uint32_t> weapon_count{0}; // 0 until the catalog was read in game; fixed afterwards
std::vector<catalog_weapon> item_catalog{};
std::atomic<uint32_t> item_catalog_count{0};
std::atomic<bool> metadata_ready{false}, item_names_ready{false};
std::vector<uint32_t> item_types; // Sorted once, then immutable.
size_t candidate_weapons=0, weapon_name_cursor=0, item_name_cursor=0;
size_t text_faults=0, text_missing=0, text_unsupported=0;
std::atomic_flag processing_names=ATOMIC_FLAG_INIT;
float catalog_timer = 0.0f;

std::atomic<uint32_t> give_request{0}; // catalog index + 1 to give on the next frame tick
std::atomic<uint32_t> give_rounds{0};
std::atomic<int> give_result{VICTORY_GAME_IDLE};
std::atomic<uint32_t> give_result_type{0};
std::atomic<uint32_t> item_give_request{0};
std::atomic<uint32_t> item_give_count{1};
std::atomic<int> item_give_result{VICTORY_GAME_IDLE};
std::atomic<uint32_t> item_give_result_type{0};
loadout_gate_fn original_loadout_gate = nullptr;
loadout_lookup_fn original_loadout_lookup = nullptr;
thread_local bool giving_weapon = false;

// The one-entry loadout handed to give_loadout. Written on the title thread right before the call.
#pragma warning(push)
#pragma warning(disable : 4324) // padded to its 16-byte alignment on purpose
struct alignas(16) weapon_loadout {
    uint8_t entry[0x30];   // item entry: +0x00 vtable, +0x1C preset hash
    uintptr_t entries[1];  // -> entry
    uint32_t id;           // the loadout record starts here: +0x00 id
    uint32_t pad0;
    uintptr_t entry_list;  // +0x08 entry pointers
    uint16_t entry_count;  // +0x10
    uint16_t pad1;
    uint32_t pad2;
};
// give_loadout's three inplace callbacks, left empty (as the title's own NPC give does).
struct alignas(16) empty_callbacks {
    uint8_t big[0x70];
    uint8_t first[0x40];
    uint8_t second[0x40];
};
#pragma warning(pop)
weapon_loadout weapon_give{};

uint8_t __fastcall loadout_gate_detour(uintptr_t owner) {
    const uint8_t allowed = original_loadout_gate(owner);
    return allowed || giving_weapon ? 1 : 0;
}

uintptr_t __fastcall loadout_lookup_detour(uint32_t id) {
    if (id == weapon_loadout_id && giving_weapon) {
        return reinterpret_cast<uintptr_t>(&weapon_give.id);
    }
    return original_loadout_lookup(id);
}

struct alignas(16) weapon_inventory_request {
    uint8_t reserved[0x28]{};
    uint64_t inventory_slot_override{0x100000001ULL};
    uint8_t context[0x34]{};
    uint32_t weapon{};
    uint32_t source_context{};
    uint32_t source_inventory{};
    uint32_t reason{weapon_inventory_reason};
    uint32_t ammo_quantity{};
    uint32_t slot_key{weapon_slot_none};
    uint32_t reserved_after_slot{};
    uint8_t flags[8]{};
};
static_assert(offsetof(weapon_inventory_request, weapon) == 0x64);
static_assert(offsetof(weapon_inventory_request, reason) == 0x70);
static_assert(offsetof(weapon_inventory_request, ammo_quantity) == 0x74);
static_assert(offsetof(weapon_inventory_request, slot_key) == 0x78);
static_assert(sizeof(weapon_inventory_request) == 0x90);

bool guarded_give_inventory_weapon(uintptr_t entity, uint32_t weapon_type, uint32_t rounds) {
    static constexpr std::array<uint8_t, 12> add_weapon_sig = {
        0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53};
    std::array<uint8_t, 12> bytes{};
    if (!host::read_memory(image_base + add_weapon_rva, bytes.data(), bytes.size()) || bytes != add_weapon_sig) {
        return false;
    }
    uint32_t entity_id = 0;
    uint32_t invalid = 0;
    if (!read(entity + player_ped_handle_offset, &entity_id) || !entity_id ||
        !read(image_base + invalid_transaction_rva, &invalid)) {
        return false;
    }
    __try {
        const uintptr_t inventory = title_function<get_inventory_fn>(get_inventory_rva)(entity_id);
        if (!inventory) {
            return false;
        }
        weapon_inventory_request request{};
        request.weapon = weapon_type;
        request.ammo_quantity = rounds;
        alignas(16) uint64_t callback[13]{};
        uint32_t transaction = invalid;
        title_function<add_weapon_fn>(add_weapon_rva)(inventory + 0x190, &transaction, &request, callback);
        return transaction != invalid && transaction != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool guarded_give_loadout(uintptr_t entity) {
    __try {
        empty_callbacks callbacks{};
        uint32_t out = 0;
        giving_weapon = true;
        title_function<give_loadout_fn>(give_loadout_rva)(&out, entity, weapon_loadout_id, weapon_give_reason, 0, 0,
            callbacks.big, callbacks.first, callbacks.second);
        giving_weapon = false;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        giving_weapon = false;
        return false;
    }
}

// Title thread. Adds the requested weapon directly to the player's inventory, falling back to a one-entry loadout.
victory_game_result perform_give(uint32_t index, uint32_t rounds) {
    const uintptr_t entity = local_player_entity();
    if (!entity) {
        return VICTORY_GAME_NO_PLAYER;
    }
    if (guarded_give_inventory_weapon(entity, weapon_catalog[index].type, rounds)) {
        return VICTORY_GAME_OK;
    }
    std::memset(&weapon_give, 0, sizeof(weapon_give));
    *reinterpret_cast<uintptr_t*>(weapon_give.entry) = image_base + loadout_item_entry_vtable_rva;
    *reinterpret_cast<uint32_t*>(weapon_give.entry + 0x1C) = weapon_catalog[index].preset;
    // +0x24: ammunition given with the weapon (0x141669750 returns it unless flag 0x4 of +0x28 asks
    // for the weapon's default); the title's own NPC entries carry e.g. 72 for a pistol.
    *reinterpret_cast<uint32_t*>(weapon_give.entry + 0x24) = rounds;
    weapon_give.entries[0] = reinterpret_cast<uintptr_t>(weapon_give.entry);
    weapon_give.id = weapon_loadout_id;
    weapon_give.entry_list = reinterpret_cast<uintptr_t>(weapon_give.entries);
    weapon_give.entry_count = 1;
    return guarded_give_loadout(entity) ? VICTORY_GAME_OK : VICTORY_GAME_FAULT;
}

int guarded_text_find(uint32_t hash, uintptr_t* value) {
    __try {
        uint64_t context = 0; // invalid: the title substitutes its current one
        *value = title_function<text_find_fn>(text_find_rva)(&context, hash, nullptr);
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 1;
    }
}

// The title's display text for a label hash, in the game's language. False when it has none.
bool game_text(uint32_t hash, char* out, size_t size) {
    uintptr_t value = 0;
    if (guarded_text_find(hash, &value) != 0) {
        ++text_faults;
        return false;
    }
    if (!value) {
        ++text_missing;
        return false;
    }
    uintptr_t vtable = 0;
    uintptr_t text = 0;
    if (!read(value, &vtable)) {
        ++text_unsupported;
        return false;
    }
    if (vtable == image_base + text_value_vtable_rva) {
        read(value + 0x08, &text);
    } else if (vtable == image_base + text_forms_vtable_rva) {
        uintptr_t forms = 0;
        if (read(value + 0x10, &forms) && forms) {
            read(forms, &text);
        }
    }
    if (!text) {
        ++text_unsupported;
        return false;
    }
    size_t length = 0;
    while (length + 1 < size) {
        char c = 0;
        if (!read(text + length, &c) || c == '\0') {
            break;
        }
        out[length++] = c;
    }
    out[length] = '\0';
    return length > 0;
}

int find_weapon(const catalog& list, size_t count, uint32_t type) {
    for (size_t i = 0; i < count; ++i) {
        if (list[i].type == type) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// How many weapon types a preset mentions (its own counts once). The plainest preset of a weapon,
// with no extra weapon attached, is the one given.
size_t preset_weapon_mentions(uintptr_t preset, const catalog& list, size_t count) {
    std::array<uint32_t, 0x20> head{};
    std::array<uint32_t, 0x40> sub{};
    if (!host::read_memory(preset, head.data(), sizeof(head))) {
        return SIZE_MAX;
    }
    uintptr_t sub_address = 0;
    std::memcpy(&sub_address, &head[4], sizeof(sub_address)); // +0x10
    if (sub_address) {
        host::read_memory(sub_address, sub.data(), sizeof(sub));
    }
    size_t mentions = 0;
    for (const uint32_t value : head) {
        mentions += find_weapon(list, count, value) >= 0 ? 1 : 0;
    }
    for (const uint32_t value : sub) {
        mentions += find_weapon(list, count, value) >= 0 ? 1 : 0;
    }
    return mentions;
}

bool build_catalog() {
    uintptr_t database = 0;
    uintptr_t entries = 0;
    uint16_t entry_count = 0;
    if (!read(image_base + item_database_rva, &database) || !database || !read(database + 0x58, &entries) ||
        !entries || !read(database + 0x60, &entry_count) || !entry_count) {
        return false; // not in game yet
    }
    // 1. Every item of the weapon kind, placeholders left out; also collect named non-weapon items.
    static catalog found{};
    size_t found_count = 0;
    std::vector<uint32_t> found_items;
    static std::array<uint8_t, item_entry_size * 64> chunk{};
    for (size_t first = 0; first < entry_count; first += 64) {
        const size_t batch = (std::min)(static_cast<size_t>(64), entry_count - first);
        if (!host::read_memory(entries + first * item_entry_size, chunk.data(), batch * item_entry_size)) {
            return false;
        }
        for (size_t i = 0; i < batch; ++i) {
            uint32_t type = 0;
            uint32_t kind = 0;
            std::memcpy(&type, &chunk[i * item_entry_size + 0x10], sizeof(type));
            std::memcpy(&kind, &chunk[i * item_entry_size + 0x18], sizeof(kind));
            if (kind == weapon_item_kind) {
                if (found_count < found.size() &&
                    std::find(placeholder_weapon_types.begin(), placeholder_weapon_types.end(), type) ==
                        placeholder_weapon_types.end()) {
                    found[found_count++] = {type, 0, {}};
                }
            } else if (type) {
                found_items.push_back(type);
            }
        }
    }
    // 2. The plainest preset of each weapon.
    uintptr_t table = 0;
    uintptr_t heap = 0;
    uint32_t preset_count = 0;
    uintptr_t offsets = 0;
    if (!read(image_base + item_preset_table_rva, &table) || !table || !read(image_base + metadata_heap_rva, &heap) ||
        !heap || !read(table + 0x14, &preset_count) || !read(table + 0x18, &offsets) || !offsets) {
        return false;
    }
    static std::array<size_t, 192> best{};
    best.fill(SIZE_MAX);
    for (uint32_t i = 0; i < preset_count; ++i) {
        uint32_t offset = 0;
        uintptr_t descriptor = 0;
        uint32_t type = 0;
        uint32_t hash = 0;
        if (!read(offsets + 4ULL * i, &offset) || !offset || !read(heap + offset + 0x28, &descriptor) ||
            !descriptor || !read(descriptor + 0x20, &type) || !read(heap + offset + 0x20, &hash)) {
            continue;
        }
        const int index = find_weapon(found, found_count, type);
        if (index < 0) {
            continue;
        }
        const size_t mentions = preset_weapon_mentions(heap + offset, found, found_count);
        if (mentions < best[static_cast<size_t>(index)]) {
            best[static_cast<size_t>(index)] = mentions;
            found[static_cast<size_t>(index)].preset = hash;
        }
    }
    // Publish the metadata to the title thread. Display text needs the title's TLS.
    candidate_weapons=0;
    for (size_t i = 0; i < found_count; ++i) {
        if (found[i].preset) weapon_catalog[candidate_weapons++]=found[i];
    }
    if (!candidate_weapons) return false;
    std::sort(found_items.begin(),found_items.end());
    found_items.erase(std::unique(found_items.begin(),found_items.end()),found_items.end());
    item_types=std::move(found_items);
    metadata_ready.store(true,std::memory_order_release);
    return true;
}

void read_catalog_names() {
    if (!metadata_ready.load(std::memory_order_acquire) || item_names_ready.load(std::memory_order_acquire) ||
        processing_names.test_and_set(std::memory_order_acquire)) return;
    struct ResetFlag { ~ResetFlag(){processing_names.clear(std::memory_order_release);} } reset;
    if (item_names_ready.load(std::memory_order_relaxed)) return;
    if (!weapon_count.load(std::memory_order_relaxed)) {
        for (unsigned budget=0; budget<8 && weapon_name_cursor<candidate_weapons; ++budget) {
            auto& weapon=weapon_catalog[weapon_name_cursor++];
            if (game_text(weapon.type,weapon.name,sizeof(weapon.name)) && weapon_names::usable(weapon.name)) {
                weapon.name_source="game-type";
            } else if (game_text(weapon.preset,weapon.name,sizeof(weapon.name)) && weapon_names::usable(weapon.name)) {
                weapon.name_source="game-preset";
            } else if (const char* name=weapon_names::find(weapon.type)) {
                weapon.name_source="reference";
                std::snprintf(weapon.name,sizeof(weapon.name),"%s",name);
            } else {
                std::snprintf(weapon.name, sizeof(weapon.name), "Silah %08X", weapon.type);
            }
        }
        if (weapon_name_cursor<candidate_weapons) return;
        const size_t count=candidate_weapons;
        std::sort(weapon_catalog.begin(), weapon_catalog.begin() + static_cast<ptrdiff_t>(count),
            [](const catalog_weapon& a, const catalog_weapon& b) { return _stricmp(a.name, b.name) < 0; });
        size_t unresolved=0;
        for (size_t index=0; index<count; ++index) {
            const auto& weapon=weapon_catalog[index];
            if (!weapon.name_source) ++unresolved;
            char line[260]{};
            std::snprintf(line,sizeof(line),"event=weapon_catalog slot=%zu/%zu type=%08X preset=%08X source=%s name=\"%s\"",
                index+1,count,weapon.type,weapon.preset,weapon.name_source ? weapon.name_source : "unresolved",weapon.name);
            host::trace(line);
        }
        host::trace("event=weapon_catalog_end total="+std::to_string(count)+" unresolved="+std::to_string(unresolved)+
            " thread=title text_faults="+std::to_string(text_faults)+" text_missing="+std::to_string(text_missing)+
            " text_unsupported="+std::to_string(text_unsupported));
        weapon_count.store(static_cast<uint32_t>(count),std::memory_order_release);
        log("%zu weapons read from the game catalog",count);
        return;
    }
    for (unsigned budget=0; budget<24 && item_name_cursor<item_types.size(); ++budget) {
        catalog_weapon item{item_types[item_name_cursor++],0,{}};
        if (game_text(item.type,item.name,sizeof(item.name)) && weapon_names::usable(item.name))
            item_catalog.push_back(item);
    }
    if (item_name_cursor<item_types.size()) return;
    std::sort(item_catalog.begin(), item_catalog.end(),
        [](const catalog_weapon& a, const catalog_weapon& b) { return _stricmp(a.name, b.name) < 0; });
    item_catalog_count.store(static_cast<uint32_t>(item_catalog.size()), std::memory_order_release);
    item_names_ready.store(true,std::memory_order_release);
    host::trace("event=item_catalog_end total="+std::to_string(item_catalog.size()));
}

} // namespace

bool bind_weapons() {
    uintptr_t mismatch = 0;
    if (!signatures_match(signatures, &mismatch)) {
        warn("weapons locked: code does not match at RVA %08llX", static_cast<unsigned long long>(mismatch));
        return false;
    }
    if (!hook(loadout_gate_rva, reinterpret_cast<void*>(&loadout_gate_detour),
            reinterpret_cast<void**>(&original_loadout_gate)) ||
        !hook(loadout_lookup_rva, reinterpret_cast<void*>(&loadout_lookup_detour),
            reinterpret_cast<void**>(&original_loadout_lookup))) {
        warn("weapons locked: the loadout hooks could not be installed");
        return false;
    }
    if (!ensure_title_tick()) {
        warn("weapons locked: the frame tick hook could not be installed");
        return false;
    }
    log("weapon give ready; the weapon list is read once in game");
    return true;
}

// Render thread: reads the list once the item database is there (in game).
void weapons_frame(float delta) {
    if (!is_available(VICTORY_GAME_FEATURE_WEAPONS) || metadata_ready.load(std::memory_order_acquire)) {
        return;
    }
    catalog_timer -= delta;
    if (catalog_timer <= 0.0f) {
        catalog_timer = 2.0f;
        build_catalog();
    }
}

// Title thread: the give asked for from a mod runs on the very next frame.
void weapons_title_tick() {
    read_catalog_names();
    if (const uint32_t item_type = item_give_request.exchange(0, std::memory_order_acq_rel); item_type != 0) {
        const uint32_t count = item_give_count.load(std::memory_order_relaxed);
        const uint32_t amount = count ? count : 1u;
        const uintptr_t entity = local_player_entity();
        victory_game_result res = VICTORY_GAME_NO_PLAYER;
        if (entity) {
            if (guarded_give_inventory_weapon(entity, item_type, amount)) {
                log("item %08X accepted by inventory add (x%u)", item_type, amount);
                res = VICTORY_GAME_OK;
            } else {
                std::memset(&weapon_give, 0, sizeof(weapon_give));
                *reinterpret_cast<uintptr_t*>(weapon_give.entry) = image_base + loadout_item_entry_vtable_rva;
                // 0x1416697A0 falls back to +0x18 32-bit item key when +0x1C preset hash is 0.
                *reinterpret_cast<uint32_t*>(weapon_give.entry + 0x18) = item_type;
                *reinterpret_cast<uint32_t*>(weapon_give.entry + 0x24) = amount;
                weapon_give.entries[0] = reinterpret_cast<uintptr_t>(weapon_give.entry);
                weapon_give.id = weapon_loadout_id;
                weapon_give.entry_list = reinterpret_cast<uintptr_t>(weapon_give.entries);
                weapon_give.entry_count = 1;
                const bool loadout_ok = guarded_give_loadout(entity);
                log("item %08X inventory add refused; loadout fallback %s", item_type, loadout_ok ? "ok" : "faulted");
                res = loadout_ok ? VICTORY_GAME_OK : VICTORY_GAME_FAULT;
            }
        }
        item_give_result.store(res, std::memory_order_release);
    }
    const uint32_t request = give_request.exchange(0, std::memory_order_acq_rel);
    if (request == 0) {
        return;
    }
    const victory_game_result result = perform_give(request - 1, give_rounds.load(std::memory_order_relaxed));
    if (result == VICTORY_GAME_FAULT) {
        set_available(VICTORY_GAME_FEATURE_WEAPONS, false);
        warn("giving weapon %08X faulted; weapons disabled", weapon_catalog[request - 1].type);
    }
    give_result.store(result, std::memory_order_release);
}

uint32_t VICTORY_MOD_CALL api_weapon_count() {
    return weapon_count.load(std::memory_order_acquire);
}

victory_game_result VICTORY_MOD_CALL api_weapon_info(uint32_t index, victory_weapon_info* out) {
    if (!out || index >= weapon_count.load(std::memory_order_acquire)) {
        return VICTORY_GAME_INVALID_ARGUMENT;
    }
    out->type = weapon_catalog[index].type;
    std::memcpy(out->name, weapon_catalog[index].name, sizeof(out->name));
    return VICTORY_GAME_OK;
}

victory_game_result VICTORY_MOD_CALL api_give_weapon(uint32_t type, uint32_t rounds) {
    if (!is_available(VICTORY_GAME_FEATURE_WEAPONS)) {
        return VICTORY_GAME_UNAVAILABLE;
    }
    const uint32_t count = weapon_count.load(std::memory_order_acquire);
    if (!count) {
        return VICTORY_GAME_NOT_READY;
    }
    const int index = find_weapon(weapon_catalog, count, type);
    if (index < 0) {
        return VICTORY_GAME_INVALID_ARGUMENT;
    }
    give_result_type.store(type, std::memory_order_relaxed);
    give_rounds.store(rounds, std::memory_order_relaxed);
    give_result.store(VICTORY_GAME_PENDING, std::memory_order_release);
    give_request.store(static_cast<uint32_t>(index) + 1, std::memory_order_release);
    return VICTORY_GAME_PENDING;
}

victory_game_result VICTORY_MOD_CALL api_give_weapon_result(uint32_t* type) {
    if (type) {
        *type = give_result_type.load(std::memory_order_relaxed);
    }
    return static_cast<victory_game_result>(give_result.load(std::memory_order_acquire));
}

victory_game_result VICTORY_MOD_CALL api_find_item(const char* name, uint32_t* type) {
    if (!name || !type) return VICTORY_GAME_INVALID_ARGUMENT;
    if (!metadata_ready.load(std::memory_order_acquire)) return VICTORY_GAME_NOT_READY;
    const std::string_view identifier(name);
    if (identifier.starts_with("consumable_") || identifier.starts_with("tool_")) {
        uint32_t key=0;
        for (unsigned char ch : identifier) {
            key+=ch;
            key+=key<<10;
            key^=key>>6;
        }
        key+=key<<3;
        key^=key>>11;
        key+=key<<15;
        if (!std::binary_search(item_types.begin(),item_types.end(),key))
            return VICTORY_GAME_INVALID_ARGUMENT;
        *type=key;
        return VICTORY_GAME_OK;
    }
    if (!item_names_ready.load(std::memory_order_acquire)) return VICTORY_GAME_PENDING;
    const auto it=std::lower_bound(item_catalog.begin(),item_catalog.end(),name,
        [](const catalog_weapon& item,const char* label){return _stricmp(item.name,label)<0;});
    if (it==item_catalog.end() || _stricmp(it->name,name)!=0) return VICTORY_GAME_INVALID_ARGUMENT;
    *type=it->type;
    return VICTORY_GAME_OK;
}

uint32_t VICTORY_MOD_CALL api_item_count() {
    return item_catalog_count.load(std::memory_order_acquire);
}

victory_game_result VICTORY_MOD_CALL api_item_info(uint32_t index, victory_weapon_info* out) {
    if (!out || index >= item_catalog_count.load(std::memory_order_acquire)) {
        return VICTORY_GAME_INVALID_ARGUMENT;
    }
    out->type = item_catalog[index].type;
    std::memcpy(out->name, item_catalog[index].name, sizeof(out->name));
    return VICTORY_GAME_OK;
}

victory_game_result VICTORY_MOD_CALL api_give_item(uint32_t type, uint32_t count) {
    if (!is_available(VICTORY_GAME_FEATURE_WEAPONS)) {
        return VICTORY_GAME_UNAVAILABLE;
    }
    if (!type || !count) {
        return VICTORY_GAME_INVALID_ARGUMENT;
    }
    item_give_result_type.store(type, std::memory_order_relaxed);
    item_give_count.store(count, std::memory_order_relaxed);
    item_give_result.store(VICTORY_GAME_PENDING, std::memory_order_release);
    item_give_request.store(type, std::memory_order_release);
    return VICTORY_GAME_PENDING;
}

victory_game_result VICTORY_MOD_CALL api_give_item_result(uint32_t* type) {
    if (type) {
        *type = item_give_result_type.load(std::memory_order_relaxed);
    }
    return static_cast<victory_game_result>(item_give_result.load(std::memory_order_acquire));
}

int VICTORY_MOD_CALL api_weapon_equipped(uint32_t type) {
    const uintptr_t info = local_player_entity();
    uint32_t handle = 0;
    uint32_t per = 0;
    uintptr_t table = 0;
    uintptr_t arrays = 0;
    if (!info || !read(info + player_ped_handle_offset, &handle) || !read(image_base + component_count_rva, &per) ||
        !read(image_base + component_index_rva, &table) || !read(image_base + component_arrays_rva, &arrays)) {
        return -1;
    }
    uint16_t index = 0xFFFF;
    uintptr_t base = 0;
    uintptr_t stride = 0;
    if (!read(table + 2ULL * ((handle & 0x1FFFF) * per + weapon_component_slot), &index) || index == 0xFFFF ||
        !read(arrays + 0x10ULL * weapon_component_slot, &base) ||
        !read(arrays + 0x10ULL * weapon_component_slot + 8, &stride)) {
        return -1;
    }
    const uintptr_t equipment = base + index * stride + 0x1410;
    std::array<uint8_t, 18> slots{};
    uintptr_t entries = 0;
    if (!host::read_memory(equipment + 0x88, slots.data(), slots.size()) || !read(equipment + 0x78, &entries)) {
        return -1;
    }
    for (const uint8_t slot : slots) {
        uintptr_t entry = 0;
        uint32_t entry_type = 0;
        if (slot != 0xFF && read(entries + 8ULL * slot, &entry) && entry && read(entry + 0x28, &entry_type) &&
            entry_type == type) {
            return 1;
        }
    }
    return 0;
}

} // namespace game
