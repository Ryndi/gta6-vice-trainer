// The player's wallet. Money is an inventory item (type hash below) held in a per-currency
// container on the ped. Its int64 quantity is the balance. Item layout: +0x18 quantity,
// +0x38 -> item definition whose +0x08 is the type hash.
#include "game.h"

#include <algorithm>

namespace game {
namespace {

constexpr uint32_t money_item_hash = 0x7C407083;
constexpr uint32_t cash_currency_hash = 0x96F2DE61;
constexpr uint32_t bank_currency_hash = 0x545AA73A;
constexpr uint32_t bank_alt_currency_hash = 0x3CC9BCDC;
constexpr uint32_t stash_currency_hash = 0xA1768710;
constexpr uintptr_t item_quantity_offset = 0x18;
constexpr uintptr_t item_definition_offset = 0x38;
constexpr uintptr_t definition_hash_offset = 0x08;

// Title functions (RVAs). All but the HUD update are read-only queries.
constexpr uintptr_t local_bank_rva = 0x00B7C910;            // int64 () - two account currencies
constexpr uintptr_t local_stash_rva = 0x00B7C990;           // int64 () - what the HUD calls the bank
constexpr uintptr_t local_cash_rva = 0x00B7C9E0;            // int64 ()
constexpr uintptr_t local_total_rva = 0x00B7CA30;           // int64 ()
constexpr uintptr_t inventory_ready_rva = 0x00129270;       // uint32 (uint32 ped[+0x0C], uint64 ped[+0x10])
constexpr uintptr_t currency_definition_rva = 0x03338D40;   // void* (uint32 currency hash)
constexpr uintptr_t inventory_for_each_rva = 0x02EB7360;    // void (ped, currency definition, callback*)
constexpr uintptr_t item_lookup_rva = 0x02EB6CA0;           // item* (item**, uint16 count, uint32 type, uint32 variant)
constexpr uintptr_t callback_copy16_rva = 0x008D04C0;       // inplace-callback copy (16-byte payload)
constexpr uintptr_t callback_noop_rva = 0x00004380;         // inplace-callback destroy (ret)
// Posts the HUD's "wallet updated" message (lock-free pool + MPSC queue). The title's own
// wallet-changed handler (00B7C840) calls it with the four local balances above.
constexpr uintptr_t wallet_hud_update_rva = 0x00B7CA60;     // void (int64 total, cash, stash, bank)

constexpr std::array<code_signature, 11> signatures = {{
    {wallet_hud_update_rva, {0x48, 0x83, 0xEC, 0x48, 0x48, 0x8D, 0x44, 0x24, 0x40, 0x4C, 0x8D, 0x5C}},
    {local_bank_rva, {0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0x05, 0x1D, 0xA5, 0xFD, 0x09, 0x48}},
    {local_stash_rva, {0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0x05, 0x9D, 0xA4, 0xFD, 0x09, 0x48}},
    {local_cash_rva, {0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0x05, 0x4D, 0xA4, 0xFD, 0x09, 0x48}},
    {local_total_rva, {0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0x05, 0xFD, 0xA3, 0xFD, 0x09, 0x48}},
    {inventory_ready_rva, {0x48, 0x89, 0xD0, 0x48, 0x85, 0xD2, 0x74, 0x0A, 0x89, 0xCA, 0x48, 0x89}},
    {currency_definition_rva, {0x56, 0x48, 0x8B, 0x05, 0x58, 0xE8, 0x87, 0x07, 0x48, 0x85, 0xC0, 0x74}},
    {inventory_for_each_rva, {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0xF8, 0x00, 0x00, 0x00}},
    {item_lookup_rva, {0x56, 0x57, 0x66, 0x85, 0xD2, 0x74, 0x6D, 0x0F, 0xB7, 0xD2, 0xC1, 0xE2}},
    {callback_copy16_rva, {0x48, 0x85, 0xC9, 0x74, 0x08, 0xC5, 0xF8, 0x10, 0x02, 0xC5, 0xF8, 0x11}},
    {callback_noop_rva, {0xC3, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC}},
}};

using balance_fn = int64_t(__fastcall*)();
using inventory_ready_fn = uint32_t(__fastcall*)(uint32_t id, uint64_t storage);
using currency_definition_fn = void*(__fastcall*)(uint32_t currency_hash);
using inventory_for_each_fn = void(__fastcall*)(uintptr_t owner, void* currency_definition, void* callback);
using item_lookup_fn = uintptr_t(__fastcall*)(uintptr_t items, uint16_t count, uint32_t type_hash, uint32_t variant);
using wallet_hud_update_fn = void(__fastcall*)(int64_t total, int64_t cash, int64_t stash, int64_t bank);

// The title's inplace callback object: a 0x50-byte buffer whose payload starts at the first
// 16-byte boundary, followed by invoke/copy/destroy pointers. invoke(payload, element, variant)
// returns nonzero to continue iterating.
#pragma warning(push)
#pragma warning(disable : 4324) // padded to its 16-byte alignment on purpose
struct alignas(16) game_callback {
    void* payload[10];
    void* invoke;
    void* copy;
    void* destroy;
};
#pragma warning(pop)
static_assert(offsetof(game_callback, invoke) == 0x50);
static_assert(offsetof(game_callback, destroy) == 0x60);

struct money_scan {
    item_lookup_fn lookup;
    uint32_t count;
    std::array<uintptr_t, 8> items;
};

constexpr int64_t max_cash = 2000000000LL; // stay clear of any 32-bit HUD arithmetic
constexpr int64_t max_wallet_cash = 20000LL;

bool plausible_balance(int64_t value) {
    return value >= 0 && value <= 1000000000000LL;
}

// Guarded calls into title code. Functions using __try hold no C++ objects.
bool guarded_balance(uintptr_t rva, int64_t* out) {
    __try {
        *out = title_function<balance_fn>(rva)();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool guarded_wallet_hud_update(int64_t total, int64_t cash, int64_t stash, int64_t bank) {
    __try {
        title_function<wallet_hud_update_fn>(wallet_hud_update_rva)(total, cash, stash, bank);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uint32_t __fastcall collect_money_item(void* payload, uintptr_t element, uint32_t variant) {
    auto* scan = *static_cast<money_scan**>(payload);
    const uintptr_t list = *reinterpret_cast<const uintptr_t*>(element + 0x08);
    const uint16_t count = *reinterpret_cast<const uint16_t*>(element + 0x10);
    const uintptr_t item = scan->lookup(list, count, money_item_hash, variant);
    if (item && scan->count < scan->items.size()) {
        scan->items[scan->count++] = item;
    }
    return 1;
}

// Mirrors the title's balance getter (RVA 00B1EF00) but collects the item pointers it would sum.
// Returns 0 on success, 1 if the inventory is not ready, 2 if the currency is unknown, 3 on fault.
int guarded_collect_money(uintptr_t ped, uint32_t currency, money_scan* scan) {
    __try {
        const uint32_t id = *reinterpret_cast<const uint32_t*>(ped + 0x0C);
        const uint64_t storage = *reinterpret_cast<const uint64_t*>(ped + 0x10);
        if (!title_function<inventory_ready_fn>(inventory_ready_rva)(id, storage)) {
            return 1;
        }
        void* definition = title_function<currency_definition_fn>(currency_definition_rva)(currency);
        if (!definition) {
            return 2;
        }
        game_callback callback{};
        callback.payload[0] = scan;
        callback.invoke = reinterpret_cast<void*>(&collect_money_item);
        callback.copy = reinterpret_cast<void*>(image_base + callback_copy16_rva);
        callback.destroy = reinterpret_cast<void*>(image_base + callback_noop_rva);
        title_function<inventory_for_each_fn>(inventory_for_each_rva)(ped, definition, &callback);
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 3;
    }
}

// A fault in the title's wallet code locks the feature for the rest of the session.
victory_game_result wallet_faulted(const char* where) {
    set_available(VICTORY_GAME_FEATURE_WALLET, false);
    warn("wallet disabled: %s faulted", where);
    return VICTORY_GAME_FAULT;
}

} // namespace

bool bind_wallet() {
    uintptr_t mismatch = 0;
    if (!signatures_match(signatures, &mismatch)) {
        warn("wallet locked: code does not match at RVA %08llX", static_cast<unsigned long long>(mismatch));
        return false;
    }
    log("wallet bound");
    return true;
}

victory_game_result VICTORY_MOD_CALL api_wallet(victory_wallet* out) {
    if (!out) {
        return VICTORY_GAME_INVALID_ARGUMENT;
    }
    if (!is_available(VICTORY_GAME_FEATURE_WALLET)) {
        return VICTORY_GAME_UNAVAILABLE;
    }
    if (!local_player_ped()) {
        return VICTORY_GAME_NO_PLAYER;
    }
    int64_t cash = 0;
    int64_t bank = 0;
    int64_t stash = 0;
    int64_t total = 0;
    if (!guarded_balance(local_cash_rva, &cash) || !guarded_balance(local_bank_rva, &bank) ||
        !guarded_balance(local_stash_rva, &stash) || !guarded_balance(local_total_rva, &total)) {
        return wallet_faulted("reading the balances");
    }
    out->cash = cash;
    out->bank = stash;
    // The title's total is cash + stash + every account currency; derive the account part from it.
    out->accounts = (std::max)(bank, total - cash - stash);
    return VICTORY_GAME_OK;
}

enum class wallet_target { cash, bank, stash };

victory_game_result add_currency_balance(uint32_t currency_hash, wallet_target kind, int64_t amount,
    int64_t* before_out, int64_t* after_out) {
    const char* name = kind == wallet_target::bank ? "bank" : (kind == wallet_target::stash ? "stash" : "cash");
    if (amount <= 0) {
        return VICTORY_GAME_INVALID_ARGUMENT;
    }
    if (!is_available(VICTORY_GAME_FEATURE_WALLET)) {
        return VICTORY_GAME_UNAVAILABLE;
    }
    const uintptr_t ped = local_player_ped();
    if (!ped) {
        return VICTORY_GAME_NO_PLAYER;
    }

    money_scan scan{};
    scan.lookup = title_function<item_lookup_fn>(item_lookup_rva);
    const int result = guarded_collect_money(ped, currency_hash, &scan);
    if (result == 3) {
        return wallet_faulted(kind == wallet_target::cash ? "the cash item scan" : "the bank/stash item scan");
    }
    if (result != 0) {
        return VICTORY_GAME_NOT_READY;
    }
    if (scan.count == 0) {
        return VICTORY_GAME_NO_CASH_ITEM;
    }

    const uintptr_t item = scan.items[0];
    uintptr_t definition = 0;
    uint32_t type_hash = 0;
    int64_t before = 0;
    if (!read(item + item_definition_offset, &definition) || !definition ||
        !read(definition + definition_hash_offset, &type_hash) || type_hash != money_item_hash ||
        !read(item + item_quantity_offset, &before) || !plausible_balance(before)) {
        warn("add %s blocked: money item failed validation (type %08X)", name, type_hash);
        return VICTORY_GAME_FAILED;
    }

    const int64_t cap = (kind == wallet_target::cash || kind == wallet_target::stash) ? max_wallet_cash : max_cash;
    const int64_t after = (std::min)(cap, amount > cap ? cap : before + amount);
    if (before_out) {
        *before_out = before;
    }
    if (after_out) {
        *after_out = after > before ? after : before;
    }
    if (after <= before) {
        return VICTORY_GAME_AT_LIMIT;
    }
    if (!host::write_memory(item + item_quantity_offset, &after, sizeof(after))) {
        return VICTORY_GAME_FAILED;
    }

    int64_t game_cash = -1;
    int64_t game_bank = -1;
    int64_t game_stash = -1;
    int64_t game_total = 0;
    bool hud_posted = false;
    if (guarded_balance(local_cash_rva, &game_cash) && guarded_balance(local_bank_rva, &game_bank) &&
        guarded_balance(local_stash_rva, &game_stash) && guarded_balance(local_total_rva, &game_total)) {
        hud_posted = guarded_wallet_hud_update(game_total, game_cash, game_stash, game_bank);
    }
    const int64_t observed = kind == wallet_target::bank ? game_bank
                           : (kind == wallet_target::stash ? game_stash : game_cash);
    log("add %s: %u item(s), quantity %lld -> %lld, title cash=%lld bank=%lld stash=%lld total=%lld, HUD update %s",
        name, scan.count, static_cast<long long>(before), static_cast<long long>(after),
        static_cast<long long>(game_cash), static_cast<long long>(game_bank), static_cast<long long>(game_stash),
        static_cast<long long>(game_total), hud_posted ? "posted" : "FAILED");
    if (observed >= 0 && observed != after && scan.count == 1) {
        warn("add %s: the title reports %lld, not %lld", name,
            static_cast<long long>(observed), static_cast<long long>(after));
    }
    return VICTORY_GAME_OK;
}

victory_game_result VICTORY_MOD_CALL api_add_cash(int64_t amount, int64_t* before_out, int64_t* after_out) {
    return add_currency_balance(cash_currency_hash, wallet_target::cash, amount, before_out, after_out);
}

victory_game_result VICTORY_MOD_CALL api_add_bank(int64_t amount, int64_t* before_out, int64_t* after_out) {
    const victory_game_result primary = add_currency_balance(bank_currency_hash, wallet_target::bank, amount, before_out, after_out);
    if (primary == VICTORY_GAME_NO_CASH_ITEM) {
        return add_currency_balance(bank_alt_currency_hash, wallet_target::bank, amount, before_out, after_out);
    }
    return primary;
}

victory_game_result VICTORY_MOD_CALL api_add_stash(int64_t amount, int64_t* before_out, int64_t* after_out) {
    return add_currency_balance(stash_currency_hash, wallet_target::stash, amount, before_out, after_out);
}

} // namespace game
