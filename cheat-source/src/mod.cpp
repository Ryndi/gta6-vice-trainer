// The cheat menu: rows in the SDK's menu (F5), each calling the SDK's game API. Nothing here knows
// a title address; the bindings, the hooks and the menu panel itself live in gta6-mod-sdk.
#include <Windows.h>
#include <victory_mod_sdk.h>

#include "vehicle_names.h"
#include "weapon_catalog_names.h"
#include "extras_catalog.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>

namespace {

constexpr const char* mod_version = TRAINER_VERSION;

const victory_mod_host_api* host_api = nullptr;
const victory_game_api* game = nullptr;
const victory_menu_api* menu = nullptr;
bool settings_available=false;
const char* local_text(const char* text) {
    if(!text || !menu || menu->struct_size<offsetof(victory_menu_api,translate)+sizeof(menu->translate) || !menu->translate)
        return text;
    return menu->translate(text);
}

const char* local_arg(const char* text) { return local_text(text); }
template<class T> T local_arg(T value) { return value; }

template<class... Args>
void local_format(char* out,size_t size,const char* format,Args... args) {
    std::snprintf(out,size,local_text(format),local_arg(args)...);
}

constexpr float teleport_height = 1.0f; // above the ground under the waypoint
constexpr int money_step_small = 1000;
constexpr int money_step_large = 100000;
constexpr int money_amount_max = 1000000000;
constexpr int cash_limit = 20000;
constexpr int stash_limit = 20000;
constexpr uint32_t weapon_rounds = 500; // given with each weapon

int world_hour = 12;
bool world_hour_read = false;
int money_amount = 10000;
int bank_amount = 10000;
int stash_amount = 10000;
uint32_t selected_weapon = 0;

// What the two lines under the title show, refreshed twice a second while the menu is open.
float info_timer = 0.0f;
victory_wallet wallet{};
victory_game_result wallet_result = VICTORY_GAME_NO_PLAYER;
victory_vec3 player_position{};
bool player_position_valid = false;

// A weapon give in flight, then the wait to see the weapon equipped.
bool weapon_give_pending = false;
float weapon_check_timer = 0.0f;
victory_weapon_info weapon_checked{};

// The vehicle models that can be spawned right now, named and sorted.
struct spawnable_model {
    uint32_t id;
    const char* name; // nullptr when the title has no display name for it
};
std::array<spawnable_model, 96> models{};
size_t model_count = 0;
size_t selected_model = 0;
float models_timer = 0.0f;
bool spawn_pending = false;
uint32_t spawn_pending_model = 0;
bool spawn_vitals_pending = false;
int spawn_category = 0;
int spawn_item_index = 0;
bool spawn_enter_vehicle = true;
int current_page = extras::Home;

template<class... Args>
void set_status(victory_menu_tone tone, const char* format,Args... args) {
    char text[200];
    local_format(text,sizeof(text),format,args...);
    menu->set_status(tone, text);
}

// "$1,234,567" (or "-$1,234").
void format_money(char* out, size_t size, int64_t value) {
    char digits[32];
    const bool negative = value < 0;
    const uint64_t magnitude = negative ? 0ULL - static_cast<uint64_t>(value) : static_cast<uint64_t>(value);
    local_format(digits, sizeof(digits), "%llu", static_cast<unsigned long long>(magnitude));
    const size_t length = std::strlen(digits);
    char grouped[48];
    size_t cursor = 0;
    for (size_t i = 0; i < length; ++i) {
        if (i != 0 && (length - i) % 3 == 0) {
            grouped[cursor++] = ',';
        }
        grouped[cursor++] = digits[i];
    }
    grouped[cursor] = '\0';
    local_format(out, size, "%s$%s", negative ? "-" : "", grouped);
}

bool locked(victory_game_feature feature, char* out, size_t size) {
    if (game->available(feature)) {
        return false;
    }
    local_format(out, size, "KİLİTLİ");
    return true;
}

void refresh_info() {
    wallet_result = game->wallet(&wallet);
    player_position_valid = game->player_position(&player_position) == VICTORY_GAME_OK;
}

// ---------------------------------------------------------------------------
// Info lines
// ---------------------------------------------------------------------------

void VICTORY_MOD_CALL wallet_line(void*, char* out, size_t size) {
    if (wallet_result != VICTORY_GAME_OK) {
        local_format(out, size, "Cüzdan: %s",
            wallet_result == VICTORY_GAME_NO_PLAYER ? "karakter henüz hazır değil" : "kilitli");
        return;
    }
    char cash[48];
    char bank[48];
    format_money(cash, sizeof(cash), wallet.cash);
    format_money(bank, sizeof(bank), wallet.bank);
    if (wallet.accounts > 0) {
        char accounts[48];
        format_money(accounts, sizeof(accounts), wallet.accounts);
        local_format(out, size, "Nakit %s     Banka %s     Hesaplar %s", cash, bank, accounts);
    } else {
        local_format(out, size, "Nakit %s     Banka %s", cash, bank);
    }
}

void VICTORY_MOD_CALL position_line(void*, char* out, size_t size) {
    if (player_position_valid) {
        local_format(out, size, "Konum  %.1f, %.1f, %.1f", player_position.x, player_position.y, player_position.z);
    } else {
        local_format(out, size, "Konum  --");
    }
}

void VICTORY_MOD_CALL vehicle_stats_line(void*, char* out, size_t size) {
    auto module = GetModuleHandleW(L"PlayerVitals.dll");
    using Fn = int(*)(int*, int*);
    const auto fn = module ? reinterpret_cast<Fn>(GetProcAddress(module, "vehicleSpawnStats")) : nullptr;
    int max_kmh = 0;
    int body_pct = -1;
    if (!fn || !fn(&max_kmh, &body_pct)) {
        if (size) out[0] = '\0';
        return;
    }
    if (max_kmh > 0 && body_pct >= 0) {
        local_format(out, size, "Maks. hız %d km/sa     Gövde %%%d", max_kmh, body_pct);
    } else if (max_kmh > 0) {
        local_format(out, size, "Maks. hız %d km/sa", max_kmh);
    } else if (body_pct >= 0) {
        local_format(out, size, "Gövde %%%d", body_pct);
    } else if (size) {
        out[0] = '\0';
    }
}

// ---------------------------------------------------------------------------
// Teleport
// ---------------------------------------------------------------------------

victory_vec3 previous_spot{};
bool previous_spot_valid = false;
std::array<victory_vec3, 3> saved_spots{};
std::array<bool, 3> saved_spot_valid{};
int slot = 0;

bool valid_position(const victory_vec3& position) {
    return std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z);
}

constexpr float waypoint_retry_delay = 1.5f;
constexpr float waypoint_confirm_timeout = 1.5f;
float waypoint_retry_remaining = 0.0f;
float waypoint_confirm_remaining = 0.0f;
victory_vec3 waypoint_target{};
victory_vec3 waypoint_origin{};

float horizontal_distance(const victory_vec3& a, const victory_vec3& b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

void update_waypoint_teleport(float delta) {
    waypoint_retry_remaining = (std::max)(0.0f, waypoint_retry_remaining - delta);
    if (waypoint_confirm_remaining <= 0.0f) return;

    waypoint_confirm_remaining -= delta;
    victory_vec3 actual{};
    if (game->player_position(&actual) == VICTORY_GAME_OK && valid_position(actual) &&
        horizontal_distance(actual, waypoint_target) <= 2.0f) {
        waypoint_confirm_remaining = 0.0f;
        set_status(VICTORY_MENU_GOOD, "İşaretli noktaya ulaştın (%.0f m)",
            horizontal_distance(waypoint_target, waypoint_origin));
    } else if (waypoint_confirm_remaining <= 0.0f) {
        set_status(VICTORY_MENU_BAD, "Varış doğrulanamadı. Bölgenin yüklenmesini bekle");
    }
}

bool spam_protection_on() {
    if (!menu || menu->struct_size < offsetof(victory_menu_api, spam_protection_enabled) + sizeof(menu->spam_protection_enabled) ||
        !menu->spam_protection_enabled) {
        return true;
    }
    return menu->spam_protection_enabled() != 0;
}

void VICTORY_MOD_CALL teleport_activate(void*) {
    if (spam_protection_on() && (waypoint_confirm_remaining > 0.0f || waypoint_retry_remaining > 0.0f)) {
        set_status(VICTORY_MENU_INFO, "Işınlanma sonrası yükleme için bekle");
        return;
    }
    victory_vec3 target{};
    switch (game->waypoint(&target)) {
    case VICTORY_GAME_OK:
        break;
    case VICTORY_GAME_NO_WAYPOINT:
        set_status(VICTORY_MENU_BAD, "Önce haritada bir nokta işaretle");
        return;
    case VICTORY_GAME_UNAVAILABLE:
        set_status(VICTORY_MENU_BAD, "Bu oyun sürümünde ışınlanma kullanılamıyor");
        return;
    default:
        set_status(VICTORY_MENU_BAD, "Harita işareti okunamadi");
        return;
    }
    if (!valid_position(target)) {
        set_status(VICTORY_MENU_BAD,"İşaretli noktanın konumu alınamadı");
        return;
    }
    target.z += teleport_height;
    victory_vec3 from{};
    if (game->player_position(&from) != VICTORY_GAME_OK || !valid_position(from)) {
        set_status(VICTORY_MENU_BAD, "Karakterin konumu okunamadı");
        return;
    }
    if (horizontal_distance(from, target) <= 2.0f) {
        set_status(VICTORY_MENU_INFO, "Zaten harita işaretinin yakınındasın");
        return;
    }
    switch (game->teleport_player(&target)) {
    case VICTORY_GAME_OK:
        previous_spot = from;
        previous_spot_valid = true;
        waypoint_target = target;
        waypoint_origin = from;
        waypoint_confirm_remaining = waypoint_confirm_timeout;
        waypoint_retry_remaining = waypoint_retry_delay;
        set_status(VICTORY_MENU_INFO, "Işınlanma gönderildi. Varış kontrol ediliyor");
        break;
    case VICTORY_GAME_PARTIAL:
        previous_spot = from;
        previous_spot_valid = true;
        waypoint_retry_remaining = waypoint_retry_delay;
        set_status(VICTORY_MENU_BAD, "Işınlanma yarıda kaldı. Geri dönüş konumu kaydedildi");
        break;
    case VICTORY_GAME_NO_PLAYER:
        set_status(VICTORY_MENU_BAD, "Karakter hazır değil. Önce hikâye moduna gir");
        break;
    case VICTORY_GAME_NOT_ON_FOOT:
        set_status(VICTORY_MENU_BAD, "Işınlanmak için araçtan in veya animasyonun bitmesini bekle");
        break;
    case VICTORY_GAME_OUT_OF_WORLD:
        set_status(VICTORY_MENU_BAD, "İşaretli nokta haritanin dışında");
        break;
    default:
        set_status(VICTORY_MENU_BAD, "Karakter taşınamadı");
        break;
    }
}

void VICTORY_MOD_CALL teleport_value(void*, char* out, size_t size) {
    locked(VICTORY_GAME_FEATURE_PLAYER, out, size);
}

// ---------------------------------------------------------------------------
// God mode, unlimited ammo and jam their guns
// ---------------------------------------------------------------------------

void VICTORY_MOD_CALL god_activate(void*) {
    const bool on = !game->god_mode();
    if (game->set_god_mode(on) != VICTORY_GAME_OK) {
        set_status(VICTORY_MENU_BAD, "Ölümsüzlük bu oyun sürümünde kullanılamıyor (6AF783D4)");
        return;
    }
    victory_counters counters{};
    game->god_mode_counters(&counters);
    set_status(on ? VICTORY_MENU_GOOD : VICTORY_MENU_INFO, "Ölümsüzlük %s (engellenen darbe: %u/%u)", on ? "AÇIK" : "KAPALI",
        counters.acted, counters.seen);
}

void VICTORY_MOD_CALL god_value(void*, char* out, size_t size) {
    if (locked(VICTORY_GAME_FEATURE_GOD_MODE, out, size)) {
        return;
    }
    if (game->god_mode()) {
        victory_counters counters{};
        game->god_mode_counters(&counters);
        local_format(out, size, "AÇIK  (%u/%u engellendi)", counters.acted, counters.seen);
    } else {
        local_format(out, size, "KAPALI");
    }
}

void VICTORY_MOD_CALL ammo_activate(void*) {
    const bool on = !game->unlimited_ammo();
    if (game->set_unlimited_ammo(on) != VICTORY_GAME_OK) {
        set_status(VICTORY_MENU_BAD, "Sınırsız mermi bu oyun sürümünde kullanılamıyor (6AF783D4)");
        return;
    }
    set_status(VICTORY_MENU_GOOD, on ? "Sınırsız mermi açık. Silahlarının mermisi azalmıyor" : "Sınırsız mermi kapalı");
}

// The jam calls came after the first hosts: an older host has no such members.
bool jam_supported() {
    return VICTORY_GAME_API_HAS(game, jam_guns_counters);
}

void VICTORY_MOD_CALL jam_activate(void*) {
    if (!jam_supported()) {
        set_status(VICTORY_MENU_BAD, "Diğer silahları etkisiz bırakmak için gta6-mod-sdk.dll dosyasını güncelle");
        return;
    }
    const bool on = !game->jam_guns();
    if (game->set_jam_guns(on) != VICTORY_GAME_OK) {
        set_status(VICTORY_MENU_BAD, "Diğer silahları etkisiz bırakma bu sürümde kullanılamıyor (6AF783D4)");
        return;
    }
    set_status(VICTORY_MENU_GOOD, on ? "Diğer karakterlerin silahları mermisiz kalıyor" : "Diğer karakterlerin silahları normale döndü");
}

void VICTORY_MOD_CALL jam_value(void*, char* out, size_t size) {
    if (!jam_supported()) {
        local_format(out, size, "YENİ SDK GEREKLİ");
        return;
    }
    if (locked(VICTORY_GAME_FEATURE_UNLIMITED_AMMO, out, size)) {
        return;
    }
    if (game->jam_guns()) {
        victory_counters counters{};
        game->jam_guns_counters(&counters);
        local_format(out, size, "AÇIK  (%u/%u boşaltıldı)", counters.acted, counters.seen);
    } else {
        local_format(out, size, "KAPALI");
    }
}

void VICTORY_MOD_CALL ammo_value(void*, char* out, size_t size) {
    if (locked(VICTORY_GAME_FEATURE_UNLIMITED_AMMO, out, size)) {
        return;
    }
    if (game->unlimited_ammo()) {
        victory_counters counters{};
        game->unlimited_ammo_counters(&counters);
        local_format(out, size, "AÇIK  (%u/%u korundu)", counters.acted, counters.seen);
    } else {
        local_format(out, size, "KAPALI");
    }
}

// ---------------------------------------------------------------------------
// Wanted: one setting out of three
// ---------------------------------------------------------------------------

constexpr const char* wanted_descriptions[3] = {
    "Polis normal şekilde davranır.",
    "Polis seni görürse yıldız verebilir ve silahını bildirebilir. Yüzünü ve kıyafetini tanıyamaz.",
    "Suçlar kaydedilmez, kovalamaca biter. Seni gören polis bir yanıp sönen yıldız verebilir. Riskli bölgeler kalır.",
};

// Hide Clothes and Face only keeps the police from learning who the player is; it cannot make them
// forget. So while they are after the player, or know them here, it is skipped and the step goes
// on to the next setting in the direction asked for: Never wanted (which ends the chase, and
// leaves the title's heat zone behind) or back to Normal.
void set_wanted(victory_wanted_mode wanted, int direction) {
    if (!game->available(VICTORY_GAME_FEATURE_WANTED)) {
        set_status(VICTORY_MENU_BAD, "Aranma ayarı bu oyun sürümünde kullanılamıyor (6AF783D4)");
        return;
    }
    victory_wanted_status wanted_status{};
    const bool status_ok = game->wanted_status(&wanted_status) == VICTORY_GAME_OK;
    bool skipped = false;
    if (wanted == VICTORY_WANTED_HIDE_IDENTITY && (!status_ok || wanted_status.police_engaged)) {
        skipped = true;
        wanted = direction < 0 ? VICTORY_WANTED_NORMAL : VICTORY_WANTED_NEVER;
    }
    if (wanted == game->wanted_mode()) {
        if (skipped) {
            set_status(VICTORY_MENU_BAD,
                "Polis peşinde veya seni burada tanıyor. Kimliğini gizleyemezsin");
        }
        return;
    }
    const auto result=game->set_wanted_mode(wanted);
    if (result!=VICTORY_GAME_OK) {
        set_status(VICTORY_MENU_BAD, result==VICTORY_GAME_UNAVAILABLE ?
            "Aranma ayarı bu oyun sürümünde kullanılamıyor (6AF783D4)" :
            "Aranma modu değiştirilemedi");
        return;
    }
    switch (wanted) {
    case VICTORY_WANTED_NORMAL:
        set_status(VICTORY_MENU_GOOD, "Aranma: Normal");
        break;
    case VICTORY_WANTED_HIDE_IDENTITY:
        set_status(VICTORY_MENU_GOOD, "Aranma: Kimlik gizli. Polis yüzünü ve kıyafetini tanıyamaz");
        break;
    case VICTORY_WANTED_NEVER:
        set_status(VICTORY_MENU_GOOD, skipped
            ? "Aranma kapalı. Polis seni tanıdığı için kimlik gizleme atlandı"
            : "Aranma kapalı. Suçların kayda geçmez");
        break;
    }
}

// Left/Right stop at the ends; Enter goes round.
void step_wanted(int direction, bool wrap) {
    int next = static_cast<int>(game->wanted_mode()) + (direction < 0 ? -1 : 1);
    if (wrap) {
        next = (next + 3) % 3;
    } else if (next < 0 || next > 2) {
        return;
    }
    set_wanted(static_cast<victory_wanted_mode>(next), direction);
}

void VICTORY_MOD_CALL wanted_activate(void*) {
    step_wanted(1, true);
}

void VICTORY_MOD_CALL wanted_adjust(void*, int direction, int, int repeat) {
    if (!repeat) { // one step for each press; holding the key does not spin through
        step_wanted(direction, true);
    }
}

void VICTORY_MOD_CALL wanted_value(void*, char* out, size_t size) {
    if (locked(VICTORY_GAME_FEATURE_WANTED, out, size)) {
        return;
    }
    victory_wanted_status wanted_status{};
    const bool readable = game->wanted_status(&wanted_status) == VICTORY_GAME_OK;
    switch (game->wanted_mode()) {
    case VICTORY_WANTED_NEVER:
        local_format(out, size, "< Aranma kapalı (%u suç, %u kovalamaca önlendi) >", wanted_status.crimes_dropped,
            wanted_status.chases_ended);
        break;
    case VICTORY_WANTED_HIDE_IDENTITY:
        local_format(out, size, "< Kimlik gizli (%u kayıt silindi) >", wanted_status.identity_wipes);
        break;
    default:
        if (!readable) {
            local_format(out, size, "< Normal >");
        } else {
            local_format(out, size, wanted_status.police_engaged ? "< Normal (seviye %d, polis peşinde) >"
                                                                 : "< Normal (seviye %d) >", wanted_status.level);
        }
        break;
    }
}

const char* VICTORY_MOD_CALL wanted_describe(void*) {
    return wanted_descriptions[std::clamp(static_cast<int>(game->wanted_mode()), 0, 2)];
}

// ---------------------------------------------------------------------------
// Money
// ---------------------------------------------------------------------------

int remaining_to_limit(int64_t current, int limit) {
    if (wallet_result != VICTORY_GAME_OK) {
        return limit;
    }
    return static_cast<int>(std::clamp<int64_t>(static_cast<int64_t>(limit) - current, 0, limit));
}

int clamped_limited_amount(int selected, int max_add) {
    const int min_add = (std::min)(money_step_small, max_add);
    return std::clamp(selected, min_add, max_add);
}

void VICTORY_MOD_CALL money_activate(void*) {
    const int amount = clamped_limited_amount(money_amount, remaining_to_limit(wallet.cash, cash_limit));
    if (amount <= 0) {
        set_status(VICTORY_MENU_INFO, "Nakit zaten üst sınırda");
        refresh_info();
        return;
    }
    int64_t before = 0;
    int64_t after = 0;
    switch (game->add_cash(amount, &before, &after)) {
    case VICTORY_GAME_OK: {
        char before_text[48];
        char after_text[48];
        format_money(before_text, sizeof(before_text), before);
        format_money(after_text, sizeof(after_text), after);
        // The HUD counter itself only redraws on a real transaction.
        set_status(VICTORY_MENU_GOOD, "Nakit %s -> %s (ekrandaki tutar sonraki alışverişte güncellenir)", before_text,
            after_text);
        break;
    }
    case VICTORY_GAME_UNAVAILABLE:
        set_status(VICTORY_MENU_BAD, "Cüzdan bu oyun sürümünde kullanılamıyor (6AF783D4)");
        break;
    case VICTORY_GAME_NO_PLAYER:
        set_status(VICTORY_MENU_BAD, "Para eklemek için hikâye moduna gir");
        break;
    case VICTORY_GAME_NOT_READY:
        set_status(VICTORY_MENU_BAD, "Envanter henüz hazır değil. Biraz sonra tekrar dene");
        break;
    case VICTORY_GAME_NO_CASH_ITEM:
        set_status(VICTORY_MENU_BAD, "Cüzdanda nakit bulunamadı. Önce biraz para kazan veya yerden al");
        break;
    case VICTORY_GAME_AT_LIMIT:
        set_status(VICTORY_MENU_INFO, "Nakit zaten üst sınırda");
        break;
    case VICTORY_GAME_FAULT:
        set_status(VICTORY_MENU_BAD, "Cüzdan hatası. Ayrıntılar gta6-mod-sdk.log dosyasında");
        break;
    default:
        set_status(VICTORY_MENU_BAD, "Nakit değiştirilemedi. Ayrıntılar gta6-mod-sdk.log dosyasında");
        break;
    }
    refresh_info();
}

void VICTORY_MOD_CALL money_adjust(void*, int direction, int large, int) {
    const int step = large ? money_step_large : money_step_small;
    const int max_add = remaining_to_limit(wallet.cash, cash_limit);
    money_amount = clamped_limited_amount(clamped_limited_amount(money_amount, max_add) + direction * step, max_add);
}

void VICTORY_MOD_CALL money_value(void*, char* out, size_t size) {
    if (locked(VICTORY_GAME_FEATURE_WALLET, out, size)) {
        return;
    }
    char money[48];
    format_money(money, sizeof(money), clamped_limited_amount(money_amount, remaining_to_limit(wallet.cash, cash_limit)));
    local_format(out, size, "<  %s  >", money);
}

void VICTORY_MOD_CALL bank_activate(void*) {
    if (!VICTORY_GAME_API_HAS(game, add_bank) || !game->add_bank) {
        set_status(VICTORY_MENU_BAD, "Bankaya para eklemek için gta6-mod-sdk.dll dosyasını güncelle");
        return;
    }
    int64_t before = 0;
    int64_t after = 0;
    switch (game->add_bank(bank_amount, &before, &after)) {
    case VICTORY_GAME_OK: {
        char before_text[48];
        char after_text[48];
        format_money(before_text, sizeof(before_text), before);
        format_money(after_text, sizeof(after_text), after);
        set_status(VICTORY_MENU_GOOD, "Banka %s -> %s (ekrandaki tutar sonraki işlemde güncellenir)", before_text,
            after_text);
        break;
    }
    case VICTORY_GAME_UNAVAILABLE:
        set_status(VICTORY_MENU_BAD, "Cüzdan bu oyun sürümünde kullanılamıyor (6AF783D4)");
        break;
    case VICTORY_GAME_NO_PLAYER:
        set_status(VICTORY_MENU_BAD, "Para eklemek için hikâye moduna gir");
        break;
    case VICTORY_GAME_NOT_READY:
        set_status(VICTORY_MENU_BAD, "Envanter henüz hazır değil. Biraz sonra tekrar dene");
        break;
    case VICTORY_GAME_NO_CASH_ITEM:
        set_status(VICTORY_MENU_BAD, "Bankada para öğesi bulunamadı");
        break;
    case VICTORY_GAME_AT_LIMIT:
        set_status(VICTORY_MENU_INFO, "Banka bakiyesi zaten üst sınırda");
        break;
    case VICTORY_GAME_FAULT:
        set_status(VICTORY_MENU_BAD, "Banka hatası. Ayrıntılar gta6-mod-sdk.log dosyasında");
        break;
    default:
        set_status(VICTORY_MENU_BAD, "Banka bakiyesi değiştirilemedi. Ayrıntılar gta6-mod-sdk.log dosyasında");
        break;
    }
    refresh_info();
}

void VICTORY_MOD_CALL bank_adjust(void*, int direction, int large, int) {
    const int step = large ? money_step_large : money_step_small;
    bank_amount = std::clamp(bank_amount + direction * step, money_step_small, money_amount_max);
}

void VICTORY_MOD_CALL bank_value(void*, char* out, size_t size) {
    if (locked(VICTORY_GAME_FEATURE_WALLET, out, size)) {
        return;
    }
    char money[48];
    format_money(money, sizeof(money), bank_amount);
    local_format(out, size, "<  %s  >", money);
}

void VICTORY_MOD_CALL stash_activate(void*) {
    if (!VICTORY_GAME_API_HAS(game, add_stash) || !game->add_stash) {
        set_status(VICTORY_MENU_BAD, "Depoya para eklemek için gta6-mod-sdk.dll dosyasını güncelle");
        return;
    }
    const int amount = clamped_limited_amount(stash_amount, remaining_to_limit(wallet.bank, stash_limit));
    if (amount <= 0) {
        set_status(VICTORY_MENU_INFO, "Depo bakiyesi zaten üst sınırda");
        refresh_info();
        return;
    }
    int64_t before = 0;
    int64_t after = 0;
    switch (game->add_stash(amount, &before, &after)) {
    case VICTORY_GAME_OK: {
        char before_text[48];
        char after_text[48];
        format_money(before_text, sizeof(before_text), before);
        format_money(after_text, sizeof(after_text), after);
        set_status(VICTORY_MENU_GOOD, "Depo %s -> %s (ekrandaki tutar sonraki işlemde güncellenir)", before_text,
            after_text);
        break;
    }
    case VICTORY_GAME_UNAVAILABLE:
        set_status(VICTORY_MENU_BAD, "Cüzdan bu oyun sürümünde kullanılamıyor (6AF783D4)");
        break;
    case VICTORY_GAME_NO_PLAYER:
        set_status(VICTORY_MENU_BAD, "Para eklemek için hikâye moduna gir");
        break;
    case VICTORY_GAME_NOT_READY:
        set_status(VICTORY_MENU_BAD, "Envanter henüz hazır değil. Biraz sonra tekrar dene");
        break;
    case VICTORY_GAME_NO_CASH_ITEM:
        set_status(VICTORY_MENU_BAD, "Depoda para öğesi bulunamadı");
        break;
    case VICTORY_GAME_AT_LIMIT:
        set_status(VICTORY_MENU_INFO, "Depo bakiyesi zaten üst sınırda");
        break;
    case VICTORY_GAME_FAULT:
        set_status(VICTORY_MENU_BAD, "Depo hatası. Ayrıntılar gta6-mod-sdk.log dosyasında");
        break;
    default:
        set_status(VICTORY_MENU_BAD, "Depo bakiyesi değiştirilemedi. Ayrıntılar gta6-mod-sdk.log dosyasında");
        break;
    }
    refresh_info();
}

void VICTORY_MOD_CALL stash_adjust(void*, int direction, int large, int) {
    const int step = large ? money_step_large : money_step_small;
    const int max_add = remaining_to_limit(wallet.bank, stash_limit);
    stash_amount = clamped_limited_amount(clamped_limited_amount(stash_amount, max_add) + direction * step, max_add);
}

void VICTORY_MOD_CALL stash_value(void*, char* out, size_t size) {
    if (locked(VICTORY_GAME_FEATURE_WALLET, out, size)) {
        return;
    }
    char money[48];
    format_money(money, sizeof(money), clamped_limited_amount(stash_amount, remaining_to_limit(wallet.bank, stash_limit)));
    local_format(out, size, "<  %s  >", money);
}

// ---------------------------------------------------------------------------
// Weapons
// ---------------------------------------------------------------------------

// Translate generic catalog terms for display only. Keep the model and its game ID intact.
std::string weapon_display_name(const victory_weapon_info& weapon) {
    // Some catalog entries share a label or lack a localized game string.
    // Match the weapon type so changing the catalog order does not change its name.
    switch (weapon.type) {
    case 0xDC972F17: return "Boru anahtarı (A)";
    case 0x2ADA4BA0: return "Boru anahtarı (B)";
    case 0xE107D85A: return "Boru anahtarı";
    case 0xF59F9D17: return "Çatal çekiç (01A)";
    case 0x573FE73A: return "Çatal çekiç (03A)";
    case 0xDFD9E0BA: return "Çekiç";
    case 0xC2D160A6: return "Alet çekici (03A)";
    case 0x6531E559: return "Somun anahtarı (A)";
    case 0x535741A4: return "Somun anahtarı (B)";
    case 0x673FE88A: return "Golf sopası";
    case 0x0208AC5F: return "Golf sopası (driver)";
    case 0x2B14D923: return "Golf sopası (demir)";
    case 0x1D1EABBB: return "Golf sopası (pata)";
    case 0x74FBF8D2: return "Mini golf patası";
    case 0x6D3C24F6: return "Golf sopası (wedge)";
    case 0xF575FF13: return "Sustalı (standart)";
    case 0x5DDF8E20: return "Güdümlü roketatar";
    }
    const char* raw = weapon.name;
    struct Term { const char* source; const char* display; };
    static constexpr Term terms[] = {
        {"Heavy Pistol","Ağır tabanca"},{"Combat Pistol","Muharebe tabancası"},
        {"Pistol","Tabanca"},{"Pistolet","Tabanca"},{"Revolver","Altıpatlar"},
        {"Assault Rifle","Piyade tüfeği"},{"Sniper Rifle","Keskin nişancı tüfeği"},
        {"Carbine Rifle","Karabina"},{"Pump Shotgun","Pompalı tüfek"},
        {"Sawed-Off Shotgun","Kesik namlulu tüfek"},{"Shotgun","Av tüfeği"},
        {"Submachine Gun","Hafif makineli silah"},{"Machine Gun","Makineli tüfek"},
        {"Rifle","Tüfek"},{"Knife","Bıçak"},{"Couteau","Bıçak"},{"Machete","Pala"},
        {"Baseball Bat","Beyzbol sopası"},{"Crowbar","Levye"},{"Hammer","Çekiç"},
        {"Flashlight","El feneri"},{"Grenade","El bombası"},{"Smoke Grenade","Sis bombası"},
        {"Tear Gas","Göz yaşartıcı gaz"},{"Molotov Cocktail","Molotof kokteyli"},
        {"Pipe","Boru"},{"Pipe Wrench","Boru anahtarı"},{"Wrench","Somun anahtarı"},
        {"Aluminum Bat","Alüminyum sopa"},{"Cleaver","Satır"},{"Combat Knife","Muharebe bıçağı"},
        {"Hunting Knife","Av bıçağı"},{"Diving Knife","Dalış bıçağı"},{"EDC Knife","Gündelik bıçak"},
        {"Bushcraft Knife","Kamp bıçağı"},{"Survival Knife","Hayatta kalma bıçağı"},
        {"Switchblade","Sustalı"},{"Brass Knuckles","Muşta"},{"Mallet","Tokmak"},
        {"Pool Cue","Bilardo ıstakası"},{"Spade","Kürek"},{"Club Hammer","Balyoz"},
        {"Torque Wrench","Tork anahtarı"},{"Metal Detector","Metal dedektörü"},
        {"Sticky Bomb","Yapışkan bomba"},{"Flash Grenade","Flaş bombası"},
        {"Frag Grenade","Parça tesirli el bombası"},{"Molotov","Molotof"},
        {"Unarmed","Silahsız"},{"Hammer (Hammer Lady)","Çekiç (Hammer Lady)"},
        {"Shovel (02A)","Kürek (Shovel 02A)"},{"Spade (02A)","Bel küreği (Spade 02A)"},
        {"Throwable item (default)","Fırlatılabilir eşya (varsayılan)"},
        {"High-tech binoculars","Gelişmiş dürbün"}
    };
    if (!weapon_names::usable(raw)) {
        raw=weapon_names::find(weapon.type);
        if (!raw) {
            char id[9]{};
            std::snprintf(id,sizeof(id),"%08X",weapon.type);
            return std::string(local_text("Adı bilinmeyen silah"))+" ("+id+")";
        }
    }
    std::string name(raw);
    for (const auto& term : terms)
        if (_stricmp(raw,term.source)==0) return local_text(term.display);
    // Parentheses in a catalog name can describe the weapon after its proper name.
    auto start=name.rfind(" (");
    if(start!=std::string::npos && name.back()==')') {
        auto kind=name.substr(start+2,name.size()-start-3);
        for(const auto& term : terms)
            if(_stricmp(kind.c_str(),term.source)==0)
                return name.substr(0,start)+" ("+local_text(term.display)+")";
    }
    return name;
}

void VICTORY_MOD_CALL weapon_activate(void*) {
    if (!game->available(VICTORY_GAME_FEATURE_WEAPONS)) {
        set_status(VICTORY_MENU_BAD, "Silah verme bu oyun sürümünde kullanılamıyor (6AF783D4)");
        return;
    }
    if (weapon_give_pending || weapon_check_timer > 0.0f) {
        set_status(VICTORY_MENU_INFO, "Önceki silah işlemi sürüyor");
        return;
    }
    victory_weapon_info weapon{};
    if (game->weapon_info(selected_weapon, &weapon) != VICTORY_GAME_OK) {
        set_status(VICTORY_MENU_INFO, "Silah listesi oyuna girince yüklenir");
        return;
    }
    if (game->give_weapon(weapon.type, weapon_rounds) != VICTORY_GAME_PENDING) {
        set_status(VICTORY_MENU_BAD, "%s şu anda verilemiyor", weapon_display_name(weapon).c_str());
        return;
    }
    weapon_checked = weapon;
    weapon_give_pending = true;
    weapon_check_timer = 0.0f;
    set_status(VICTORY_MENU_INFO, "%s veriliyor...", weapon_display_name(weapon).c_str());
}

void VICTORY_MOD_CALL weapon_adjust(void*, int direction, int large, int) {
    const uint32_t count = game->weapon_count();
    if (!count) {
        return;
    }
    const uint32_t step = (std::min)(large ? 10u : 1u, count);
    selected_weapon = (selected_weapon % count + count + (direction > 0 ? step : count - step)) % count;
}

void VICTORY_MOD_CALL weapon_value(void*, char* out, size_t size) {
    if (locked(VICTORY_GAME_FEATURE_WEAPONS, out, size)) {
        return;
    }
    const uint32_t count = game->weapon_count();
    victory_weapon_info weapon{};
    if (!count || game->weapon_info(selected_weapon % count, &weapon) != VICTORY_GAME_OK) {
        local_format(out, size, "yükleniyor...");
        return;
    }
    local_format(out, size, "<  %s  (%u/%u)  >", weapon_display_name(weapon).c_str(), selected_weapon % count + 1, count);
}

// The give runs on the game's next update; the game then equips through a deferred transaction.
int inventory_control(int operation,uint32_t type=0) {
    auto module=GetModuleHandleW(L"PlayerVitals.dll");
    using Fn=int(*)(int,uint32_t);
    const auto fn=module ? reinterpret_cast<Fn>(GetProcAddress(module,"inventoryControl")) : nullptr;
    return fn ? fn(operation,type) : 0;
}
struct Supply { const char* label; const char* lookup[4]; };
constexpr Supply supplies[] = {
    {"Sigara", {"consumable_pocket_cigarettes_001","Cigarettes","Cigarette","Sigara"}},
    {"Adrenalin", {"consumable_pocket_bullshark_001","Adrenaline","Adrenalin"}},
    {"Zombix", {"consumable_pocket_pills_001","Zombix","Painkillers","Ağrı kesici"}},
    {"Bandaj", {"Bandage","Bandaj"}},
    {"Macizo puro", {"consumable_pocket_cigars_001","Macizo Cigar","Macizo puro"}},
    {"Driip vape", {"consumable_pocket_vape_001","Driip Vape"}},
    {"Pure Manifestick", {"consumable_pocket_manifestick_002","Pure Manifestick"}},
    {"Vitality Manifestick", {"consumable_pocket_manifestick_001","Vitality Manifestick"}},
};
constexpr Supply equipment[] = {
    {"Paraşüt", {"tool_parachute_backpack","Parachute","Paraşüt"}},
    {"Polis tarayıcı", {"tool_police_scanner","Police Scanner","Polis tarayıcı"}},
    {"Key Cloner", {"tool_key_cloner","Key Cloner"}},
};
template<auto& list> int supply_index=0;
const Supply* pending_supply=nullptr;
size_t supply_query=0;
bool supply_submitted=false;
bool supply_sdk_pending=false;
uint32_t supply_type=0;
int supply_before_count=-1;
float supply_check_timer=0.0f;
template<auto& list>
void VICTORY_MOD_CALL supply_adjust(void*,int direction,int,int) {
    constexpr int count=static_cast<int>(std::size(list));
    auto& index=supply_index<list>;
    index=(index+direction%count+count)%count;
}
template<auto& list>
void VICTORY_MOD_CALL supply_value(void*,char* out,size_t n) {
    local_format(out,n,"< %s >",local_text(list[supply_index<list>].label));
}
template<auto& list>
void VICTORY_MOD_CALL supply_activate(void*) {
    if (pending_supply) { set_status(VICTORY_MENU_INFO,"Önceki eşya işlemi sürüyor"); return; }
    if (!VICTORY_GAME_API_HAS(game,find_item) || !game->find_item) {
        set_status(VICTORY_MENU_BAD,"Bu SDK eşya kataloğunu desteklemiyor");return;
    }
    pending_supply=&list[supply_index<list>];
    supply_query=0;
    supply_submitted=false;
    supply_sdk_pending=false;
    supply_type=0;
    supply_before_count=-1;
    supply_check_timer=0.0f;
    set_status(VICTORY_MENU_INFO,"%s katalogda aranıyor",local_text(pending_supply->label));
}
void update_supply(float delta) {
    if (!pending_supply) return;
    const char* label=local_text(pending_supply->label);
    if(supply_sdk_pending) {
        const auto result=game->give_item_result(nullptr);
        if(result==VICTORY_GAME_PENDING) return;
        supply_sdk_pending=false;
        if(result==VICTORY_GAME_OK) {
            supply_submitted=true;
            supply_check_timer=1.5f;
            set_status(VICTORY_MENU_INFO,"%s envantere ekleniyor...",label);
            return;
        }
        inventory_control(4,0);
        set_status(VICTORY_MENU_BAD,"%s envantere eklenemedi",label);
    } else if(supply_submitted) {
        if(supply_check_timer>0.0f) {
            const int current=inventory_control(4,supply_type);
            if(supply_before_count<0 && current>=0) supply_before_count=current;
            if(supply_before_count>=0 && current>supply_before_count) {
                inventory_control(4,0);
                set_status(VICTORY_MENU_GOOD,"%s envantere eklendi (+1)",label);
                pending_supply=nullptr;
                return;
            }
            supply_check_timer-=delta;
            if(supply_check_timer>0.0f) return;
            inventory_control(4,0);
            if(supply_before_count>=0 && inventory_control(1,supply_type)) {
                supply_check_timer=0.0f;
                return;
            }
            set_status(supply_before_count<0 ? VICTORY_MENU_GOOD : VICTORY_MENU_INFO,
                supply_before_count<0 ? "%s envantere eklendi (+1)" : "%s: miktar artışı doğrulanamadı",label);
            pending_supply=nullptr;
            return;
        }
        const int result=inventory_control(2);
        if (!result)return;
        set_status(result>0 ? VICTORY_MENU_GOOD : VICTORY_MENU_INFO,
            result>0 ? "%s envantere eklendi (+1)" : "%s: miktar artışı doğrulanamadı",label);
    } else {
        const auto& lookup=pending_supply->lookup;
        uint32_t type=0;
        const auto result=game->find_item(lookup[supply_query],&type);
        if(result==VICTORY_GAME_PENDING)return;
        if(result==VICTORY_GAME_INVALID_ARGUMENT && supply_query+1<std::size(lookup) && lookup[supply_query+1]) {
            ++supply_query;
            return;
        }
        if(result==VICTORY_GAME_OK) {
            if(VICTORY_GAME_API_HAS(game,give_item) && game->give_item && game->give_item_result) {
                supply_type=type;
                supply_before_count=inventory_control(4,type);
                if(game->give_item(type,1)==VICTORY_GAME_PENDING) {
                    supply_sdk_pending=true;
                    set_status(VICTORY_MENU_INFO,"%s envantere ekleniyor...",label);
                    return;
                }
                inventory_control(4,0);
            }
            if(inventory_control(1,type)) {
                supply_submitted=true;
                set_status(VICTORY_MENU_INFO,"%s envantere ekleniyor...",label);
                return;
            }
        }
        set_status(VICTORY_MENU_INFO,result==VICTORY_GAME_INVALID_ARGUMENT ?
            "%s bu adla katalogda bulunamadı" : "%s: karakter veya katalog hazır değil",label);
    }
    pending_supply=nullptr;
}
bool hand_attempted=false;
void update_weapon_give(float delta) {
    if (weapon_give_pending) {
        const victory_game_result result = game->give_weapon_result(nullptr);
        if (result == VICTORY_GAME_PENDING) {
            return;
        }
        weapon_give_pending = false;
        if (result == VICTORY_GAME_OK) {
            weapon_check_timer = 2.5f;
            hand_attempted=false;
            inventory_control(0,weapon_checked.type);
            set_status(VICTORY_MENU_INFO, "%s: kuşanma kontrol ediliyor...", weapon_display_name(weapon_checked).c_str());
        } else if (result == VICTORY_GAME_NO_PLAYER) {
            set_status(VICTORY_MENU_BAD, "Karakter henüz hazır değil");
        } else {
            set_status(VICTORY_MENU_BAD, "%s verilirken hata oluştu. Silah verme kapatıldı (gta6-mod-sdk.log)",
                weapon_display_name(weapon_checked).c_str());
        }
        return;
    }
    if (weapon_check_timer <= 0.0f) {
        return;
    }
    const int sdk_equipped = game->weapon_equipped(weapon_checked.type);
    const bool equipped = sdk_equipped == 1 || inventory_control(3, weapon_checked.type) == 1;
    weapon_check_timer -= delta;
    if (!hand_attempted && !equipped && weapon_check_timer<=1.4f) {
        hand_attempted=true;
        inventory_control(0,weapon_checked.type);
    }
    if (equipped) {
        weapon_check_timer = 0.0f;
        set_status(VICTORY_MENU_GOOD, "%s kuşanıldı", weapon_display_name(weapon_checked).c_str());
    } else if (weapon_check_timer <= 0.0f) {
        set_status(VICTORY_MENU_INFO, "%s: verme isteği işlendi, kuşanma doğrulanamadı",
            weapon_display_name(weapon_checked).c_str());
    }
}

// ---------------------------------------------------------------------------
// Vehicles (the row is hidden while the SDK keeps spawning switched off)
// ---------------------------------------------------------------------------

const char* vehicle_display_name(uint32_t hash) {
    const vehicle_name* begin = std::begin(vehicle_names);
    const vehicle_name* end = std::end(vehicle_names);
    const vehicle_name* it = std::lower_bound(begin, end, hash,
        [](const vehicle_name& entry, uint32_t key) { return entry.hash < key; });
    return it != end && it->hash == hash ? it->text : nullptr;
}

// Named vehicles alphabetically first, then the unnamed ones by model id.
void refresh_models() {
    const uint32_t previous_id = model_count ? models[selected_model].id : 0;
    size_t count = 0;
    const uint32_t available = game->vehicle_model_count();
    for (uint32_t i = 0; i < available && count < models.size(); ++i) {
        victory_vehicle_model model{};
        if (game->vehicle_model_info(i, &model) == VICTORY_GAME_OK) {
            models[count++] = {model.model_id, vehicle_display_name(model.name_hash)};
        }
    }
    std::sort(models.begin(), models.begin() + static_cast<ptrdiff_t>(count),
        [](const spawnable_model& a, const spawnable_model& b) {
            if ((a.name != nullptr) != (b.name != nullptr)) {
                return a.name != nullptr;
            }
            if (a.name && b.name) {
                return _stricmp(a.name, b.name) < 0;
            }
            return (a.id & 0x3FFFFF) < (b.id & 0x3FFFFF);
        });
    model_count = count;
    selected_model = 0;
    for (size_t i = 0; i < count; ++i) {
        if (models[i].id == previous_id) {
            selected_model = i;
        }
    }
}

int vehicle_spawn_control(int op, int arg1 = 0, int arg2 = 0) {
    auto module = GetModuleHandleW(L"PlayerVitals.dll");
    using Fn = int(*)(int, int, int);
    const auto fn = module ? reinterpret_cast<Fn>(GetProcAddress(module, "vehicleSpawnControl")) : nullptr;
    return fn ? fn(op, arg1, arg2) : 0;
}

int vehicle_spawn_info(int category, int index, uint64_t* model, char* display, int display_cap,
                       char* internal_name, int internal_cap) {
    auto module = GetModuleHandleW(L"PlayerVitals.dll");
    using Fn = int(*)(int, int, uint64_t*, char*, int, char*, int);
    const auto fn = module ? reinterpret_cast<Fn>(GetProcAddress(module, "vehicleSpawnInfo")) : nullptr;
    return fn ? fn(category, index, model, display, display_cap, internal_name, internal_cap) : 0;
}

bool vehicle_spawn_vitals_ready() {
    return vehicle_spawn_control(1, 0, 0) > 0 && vehicle_spawn_control(5, 0, 0) > 0;
}

int VICTORY_MOD_CALL spawn_category_visible(void*) {
    return current_page == extras::Vehicle && vehicle_spawn_vitals_ready();
}

void VICTORY_MOD_CALL spawn_category_adjust(void*, int direction, int, int) {
    const int cats = vehicle_spawn_control(5, 0, 0);
    if (cats <= 0) return;
    spawn_category = (spawn_category % cats + cats + (direction > 0 ? 1 : cats - 1)) % cats;
    spawn_item_index = 0;
}

void VICTORY_MOD_CALL spawn_category_value(void*, char* out, size_t size) {
    const int cats = vehicle_spawn_control(5, 0, 0);
    if (cats <= 0) {
        local_format(out, size, "hazır değil");
        return;
    }
    const int cat = (spawn_category % cats + cats) % cats;
    char name[96]{};
    if (!vehicle_spawn_info(-1, cat, nullptr, name, static_cast<int>(sizeof(name)), nullptr, 0)) {
        local_format(out, size, "hazır değil");
        return;
    }
    local_format(out, size, "<  %s  (%d/%d)  >", local_text(name), cat + 1, cats);
}

int VICTORY_MOD_CALL spawn_visible(void*) {
    return current_page == extras::Vehicle &&
        (vehicle_spawn_vitals_ready() || game->available(VICTORY_GAME_FEATURE_VEHICLES));
}

int VICTORY_MOD_CALL spawn_enter_visible(void*) {
    return current_page == extras::Vehicle && vehicle_spawn_vitals_ready();
}

void VICTORY_MOD_CALL spawn_enter_activate(void*) {
    spawn_enter_vehicle = !spawn_enter_vehicle;
    set_status(VICTORY_MENU_INFO, spawn_enter_vehicle
        ? "Çağrılan araca otomatik binilecek"
        : "Araç kilidi açık olarak yanına bırakılacak");
}

void VICTORY_MOD_CALL spawn_enter_value(void*, char* out, size_t size) {
    local_format(out, size, "%s", local_text(spawn_enter_vehicle ? "AÇIK" : "KAPALI"));
}

const char* VICTORY_MOD_CALL spawn_describe(void*) {
    if (vehicle_spawn_vitals_ready()) {
        const int count = vehicle_spawn_control(1, spawn_category, 0);
        if (count > 0) {
            const int idx = (spawn_item_index % count + count) % count;
            const int kmh = vehicle_spawn_control(7, spawn_category, idx);
            if (kmh > 0) {
                static char desc_buf[200];
                local_format(desc_buf, sizeof(desc_buf),
                    "Seçili aracı önünde oluşturur (Shift: 10 atla) | Maks. hız: ~%d km/sa", kmh);
                return desc_buf;
            }
        }
        return local_text("Seçili aracı önünde oluşturur. Shift ile listede onar onar ilerlersin.");
    }
    return local_text("Seçtiğin aracı yanında oluşturur.");
}

void VICTORY_MOD_CALL spawn_activate(void*) {
    if (vehicle_spawn_vitals_ready()) {
        if (spawn_vitals_pending || vehicle_spawn_control(4, 0, 0)) {
            set_status(VICTORY_MENU_INFO, "Önceki işlem sürüyor");
            return;
        }
        if (!vehicle_spawn_control(0, 0, 0)) {
            set_status(VICTORY_MENU_BAD, "Araç çağırma kullanılamıyor");
            return;
        }
        const int count = vehicle_spawn_control(1, spawn_category, 0);
        if (count <= 0) {
            set_status(VICTORY_MENU_BAD, "Bu sınıfta araç modeli bulunamadı");
            return;
        }
        const int idx = (spawn_item_index % count + count) % count;
        char name[128]{};
        vehicle_spawn_info(spawn_category, idx, nullptr, name, static_cast<int>(sizeof(name)), nullptr, 0);
        const int encoded = (idx & 0xFFFF) | (spawn_enter_vehicle ? 0x10000 : 0);
        const int queued = vehicle_spawn_control(2, spawn_category, encoded);
        if (queued < 0) {
            set_status(VICTORY_MENU_INFO, "Önceki işlem sürüyor");
            return;
        }
        if (queued == 0) {
            set_status(VICTORY_MENU_BAD, "Araç çağırma kullanılamıyor");
            return;
        }
        spawn_vitals_pending = true;
        set_status(VICTORY_MENU_INFO, "%s çağrılıyor...", name[0] ? local_text(name) : local_text("Araç"));
        return;
    }
    if (spawn_pending) {
        set_status(VICTORY_MENU_INFO, "Önceki işlem sürüyor");
        return;
    }
    if (!model_count) refresh_models();
    if (!model_count) {
        set_status(VICTORY_MENU_BAD, "Henüz araç modeli yok. Oyunun park halinde bir araç yerleştirmesini bekle");
        return;
    }
    const spawnable_model& model = models[selected_model];
    if (game->spawn_vehicle(model.id) != VICTORY_GAME_PENDING) {
        set_status(VICTORY_MENU_BAD, "Araç çağırma kullanılamıyor");
        return;
    }
    spawn_pending = true;
    spawn_pending_model = model.id;
    if (model.name) {
        set_status(VICTORY_MENU_INFO, "%s çağrılıyor...", model.name);
    } else {
        set_status(VICTORY_MENU_INFO, "%u numaralı model çağrılıyor...", model.id & 0x3FFFFF);
    }
}

void VICTORY_MOD_CALL spawn_adjust(void*, int direction, int large, int) {
    if (vehicle_spawn_vitals_ready()) {
        const int count = vehicle_spawn_control(1, spawn_category, 0);
        if (count <= 0) return;
        const int step = (std::min)(large ? 10 : 1, count);
        spawn_item_index = (spawn_item_index % count + count + (direction > 0 ? step : count - step)) % count;
        return;
    }
    if (model_count) {
        selected_model = (selected_model + model_count + (direction > 0 ? 1 : model_count - 1)) % model_count;
    }
}

void VICTORY_MOD_CALL spawn_value(void*, char* out, size_t size) {
    if (vehicle_spawn_vitals_ready()) {
        const int count = vehicle_spawn_control(1, spawn_category, 0);
        if (count <= 0) {
            local_format(out, size, "model yüklenmedi");
            return;
        }
        const int idx = (spawn_item_index % count + count) % count;
        char name[128]{};
        if (!vehicle_spawn_info(spawn_category, idx, nullptr, name, static_cast<int>(sizeof(name)), nullptr, 0)) {
            local_format(out, size, "model yüklenmedi");
            return;
        }
        local_format(out, size, "<  %s  (%d/%d)  >", local_text(name), idx + 1, count);
        return;
    }
    if (!model_count) {
        local_format(out, size, "model yüklenmedi");
        return;
    }
    const spawnable_model& model = models[selected_model];
    if (model.name) {
        local_format(out, size, "<  %s  (%zu/%zu)  >", model.name, selected_model + 1, model_count);
    } else {
        local_format(out, size, "<  model %u  (%zu/%zu)  >", model.id & 0x3FFFFF, selected_model + 1, model_count);
    }
}

void update_spawn() {
    if (spawn_vitals_pending) {
        const int done = vehicle_spawn_control(3, 0, 0);
        if (done == 0) {
            if (!vehicle_spawn_control(4, 0, 0)) {
                return;
            }
            return;
        }
        spawn_vitals_pending = false;
        switch (done) {
        case 1:
            set_status(VICTORY_MENU_GOOD, "Araç önünde oluşturuldu (kilidi açıldı)");
            break;
        case 2:
            set_status(VICTORY_MENU_GOOD, "Araç oluşturuldu ve sürücü koltuğuna geçildi");
            break;
        case -1:
            set_status(VICTORY_MENU_BAD, "Araç çağırmak için karakterin hazır olmasını bekle");
            break;
        case -2:
            set_status(VICTORY_MENU_BAD, "Kopyalanacak mevcut veya yakında araç bulunamadı");
            break;
        case -3:
            set_status(VICTORY_MENU_BAD, "Bu araç modeli bu oyun oturumunda kullanılamıyor");
            break;
        case -4:
            set_status(VICTORY_MENU_BAD, "Araç modeli yüklenirken zaman aşımı oluştu");
            break;
        case -5:
            set_status(VICTORY_MENU_BAD, "Oyun aracı reddetti. Başka bir model seç");
            break;
        case -7:
            set_status(VICTORY_MENU_INFO, "Araç oluşturuldu ancak sürücü koltuğuna geçiş doğrulanamadı");
            break;
        case -8:
            set_status(VICTORY_MENU_BAD, "Bu oturumda özel araç görünümü uygulanamıyor");
            break;
        case -9:
            set_status(VICTORY_MENU_BAD, "Hellfire oluşturuldu ancak Devil's Rope görünümü doğrulanamadı");
            break;
        default:
            set_status(VICTORY_MENU_BAD, "Araç çağrılamadı. Tekrar dene veya başka model seç (gta6-mod-sdk.log)");
            break;
        }
        return;
    }
    if (!spawn_pending) {
        return;
    }
    uint32_t model_id=0;
    const victory_game_result result = game->spawn_vehicle_result(&model_id);
    if (result == VICTORY_GAME_PENDING) {
        return;
    }
    spawn_pending = false;
    if (model_id!=spawn_pending_model) {
        set_status(VICTORY_MENU_BAD, "Araç çağırma sonucu doğrulanamadı");
        return;
    }
    switch (result) {
    case VICTORY_GAME_OK:
        set_status(VICTORY_MENU_GOOD, "Araç önünde oluşturuldu");
        break;
    case VICTORY_GAME_NO_SPACE:
        set_status(VICTORY_MENU_BAD, "Önceki araçlar yeri kapatıyor. Biraz ilerleyip tekrar dene");
        break;
    case VICTORY_GAME_NOT_READY:
        set_status(VICTORY_MENU_BAD, "Oyunun park halinde bir araç yerleştirmesini bekle");
        break;
    case VICTORY_GAME_INVALID_ARGUMENT:
        set_status(VICTORY_MENU_BAD, "Bu modelin verisi artık yok. Başka bir model seç");
        break;
    case VICTORY_GAME_REFUSED:
        set_status(VICTORY_MENU_BAD, "Oyun aracı reddetti. Başka bir model seç");
        break;
    case VICTORY_GAME_NO_PLAYER:
        set_status(VICTORY_MENU_BAD, "Araç çağırmak için karakterin hazır olmasını bekle");
        break;
    default:
        set_status(VICTORY_MENU_BAD, "Araç çağrılamadı. Tekrar dene veya başka model seç (gta6-mod-sdk.log)");
        break;
    }
}

// ---------------------------------------------------------------------------
// Time of day
// ---------------------------------------------------------------------------

void VICTORY_MOD_CALL time_activate(void*) {
    switch (game->set_world_time(static_cast<uint32_t>(world_hour), 0)) {
    case VICTORY_GAME_OK:
        set_status(VICTORY_MENU_GOOD, "Saat %02d:00 olarak ayarlandı", world_hour);
        break;
    case VICTORY_GAME_UNAVAILABLE:
        set_status(VICTORY_MENU_BAD, "Oyun saati henüz hazır değil");
        break;
    default:
        set_status(VICTORY_MENU_BAD, "Oyun saatine erişilemedi");
        break;
    }
}

void VICTORY_MOD_CALL time_adjust(void*, int direction, int, int) {
    world_hour = (world_hour + direction + 24) % 24;
}

void VICTORY_MOD_CALL time_value(void*, char* out, size_t size) {
    if (!locked(VICTORY_GAME_FEATURE_WORLD_CLOCK, out, size)) {
        local_format(out, size, "<  %02d:00  >", world_hour);
    }
}

// ---------------------------------------------------------------------------
// Callbacks
// ---------------------------------------------------------------------------

struct row {
    const char* label;
    const char* description;
    void(VICTORY_MOD_CALL* on_activate)(void*);
    void(VICTORY_MOD_CALL* on_adjust)(void*, int, int, int);
    void(VICTORY_MOD_CALL* value)(void*, char*, size_t);
    const char*(VICTORY_MOD_CALL* describe)(void*);
    int(VICTORY_MOD_CALL* visible)(void*);
};

// The Darner-loaded companion lives for the process lifetime.
int vitals(int action) {
    using Control = int (*)(int);
    static Control control = nullptr;
    if (!control) {
        HMODULE module = GetModuleHandleW(L"PlayerVitals.dll");
        if (module) control = reinterpret_cast<Control>(GetProcAddress(module, "vitalsControl"));
    }
    return control ? control(action) : 0;
}

void request_vital(int action) {
    if (!vitals(action)) set_status(VICTORY_MENU_BAD, "Karakter hazır değil veya önceki işlem sürüyor");
    else if (action == 3) set_status(VICTORY_MENU_GOOD, "Sınırsız dayanıklılık %s", vitals(4) ? "açık" : "kapalı");
    else set_status(VICTORY_MENU_INFO, "İstek gönderildi");
}
void VICTORY_MOD_CALL heal_player(void*) { request_vital(1); }
void VICTORY_MOD_CALL restore_stamina(void*) { request_vital(2); }
void VICTORY_MOD_CALL toggle_stamina(void*) { request_vital(3); }
void VICTORY_MOD_CALL stamina_value(void*, char* out, size_t size) {
    local_format(out, size, "%s", vitals(4) ? "AÇIK" : (vitals(0) ? "KAPALI" : "BEKLE"));
}

void VICTORY_MOD_CALL refill_focus(void*) {
    if (!vitals(8)) {
        set_status(VICTORY_MENU_INFO, "Odak yenileme bu oturumda hazır değil");
        return;
    }
    request_vital(7);
}

int focus_lock_state() {
    return VICTORY_GAME_API_HAS(game,focus_lock_state) && game->focus_lock_state ? game->focus_lock_state() : -1;
}

void VICTORY_MOD_CALL toggle_focus_lock(void*) {
    const int state = focus_lock_state();
    if (state < 0 || !game->set_focus_lock || !game->set_focus_lock(!state)) {
        set_status(VICTORY_MENU_BAD, "Odak göstergesi bu sürümde doğrulanamadı");
        return;
    }
    set_status(VICTORY_MENU_GOOD, "Sınırsız odak %s", state ? "kapalı" : "açık");
}

void VICTORY_MOD_CALL focus_lock_value(void*, char* out, size_t size) {
    const int state = focus_lock_state();
    local_format(out, size, "%s", state<0 ? "KİLİTLİ" : (state ? "AÇIK" : "KAPALI"));
}

void VICTORY_MOD_CALL select_slot(void*, int direction, int, int) { slot = (slot + direction + 3) % 3; }
void VICTORY_MOD_CALL slot_name(void*, char* out, size_t n) {
    local_format(out, n, "%d / 3 - %s", slot+1, saved_spot_valid[slot] ? "kayıtlı" : "boş");
}
void VICTORY_MOD_CALL save_spot(void*) {
    victory_vec3 here{};
    if (game->player_position(&here) != VICTORY_GAME_OK || !valid_position(here)) { set_status(VICTORY_MENU_BAD,"Karakter hazır değil"); return; }
    saved_spots[slot] = here; saved_spot_valid[slot] = true;
    set_status(VICTORY_MENU_GOOD,"Konum bu oturum için %d numaralı yuvaya kaydedildi", slot+1);
}
void move_to(victory_vec3 target) {
    victory_vec3 here{};
    if (!valid_position(target) || game->player_position(&here) != VICTORY_GAME_OK || !valid_position(here)) {
        set_status(VICTORY_MENU_BAD,"Işınlanamadın. Yaya durumdayken tekrar dene");
        return;
    }
    const auto result=game->teleport_player(&target);
    if (result!=VICTORY_GAME_OK && result!=VICTORY_GAME_PARTIAL) {
        set_status(VICTORY_MENU_BAD,"Işınlanamadın. Yaya durumdayken tekrar dene");
        return;
    }
    waypoint_confirm_remaining=0.0f;
    previous_spot = here; previous_spot_valid = true;
    if (result==VICTORY_GAME_PARTIAL) {
        set_status(VICTORY_MENU_BAD,"Işınlanma yarıda kaldı. Geri dönüş konumu kaydedildi");
        return;
    }
    set_status(VICTORY_MENU_GOOD,"Işınlandın");
}
void VICTORY_MOD_CALL return_to_slot(void*) {
    if (saved_spot_valid[slot]) move_to(saved_spots[slot]); else set_status(VICTORY_MENU_BAD,"Kayıt yuvası boş");
}
void VICTORY_MOD_CALL undo_teleport(void*) {
    if (previous_spot_valid) move_to(previous_spot); else set_status(VICTORY_MENU_BAD,"Geri alınacak ışınlanma yok");
}
void VICTORY_MOD_CALL skyfall(void*) {
    victory_vec3 here{};
    if (game->player_position(&here) != VICTORY_GAME_OK || !valid_position(here)) {set_status(VICTORY_MENU_BAD,"Karakter hazır değil");return;}
    here.z += 100.f; move_to(here);
}
void VICTORY_MOD_CALL extra_apply(void* u);
void VICTORY_MOD_CALL extra_value(void* u,char* out,size_t n);
struct ExtraRow { int id; int choice; };
extern std::array<ExtraRow, extras::Count> extra_rows;
template <extras::Id Id>
void VICTORY_MOD_CALL extra_row_apply(void*) { extra_apply(&extra_rows[Id]); }
template <extras::Id Id>
void VICTORY_MOD_CALL extra_row_value(void*, char* out, size_t n) { extra_value(&extra_rows[Id], out, n); }

constexpr row rows[] = {
    {"Canı doldur", "Oynadığın karakterin canını doldurur.", heal_player, nullptr, nullptr, nullptr, nullptr},
    {"Dayanıklılığı yenile", "Dayanıklılığı bir kez doldurur.", restore_stamina, nullptr, nullptr, nullptr, nullptr},
    {"Odağı yenile", "Etkin odak yeteneğini şarj etmeyi dener.", refill_focus, nullptr, nullptr, nullptr, nullptr},
    {"Sınırsız odak", "Odak göstergesinin azalmasını engeller.", toggle_focus_lock, nullptr, focus_lock_value, nullptr, nullptr},
    {"Sınırsız dayanıklılık", "Kapatana kadar dayanıklılığı dolu tutar.", toggle_stamina, nullptr, stamina_value, nullptr, nullptr},
    {"İşaretli noktaya ışınlan", "Haritada işaretlediğin noktaya gider.", teleport_activate, nullptr,
        teleport_value, nullptr, nullptr},
    {"Ölümsüzlük", "Hasar almazsın. Bindiğin araç hasar alabilir.", god_activate, nullptr, god_value,
        nullptr, nullptr},
    {"Sınırsız mermi", "Yalnızca senin silahlarının mermisi azalmaz.", ammo_activate, nullptr,
        ammo_value, nullptr, nullptr},
    {"Diğer silahları etkisiz bırak",
        "Diğer karakterlerin silahları bir atıştan sonra boşalır. Şarjör değiştirseler de ateş edemezler.",
        jam_activate, nullptr, jam_value, nullptr, nullptr},
    {"Patlayıcı mermiler", "Nişan alınan hedefe veya vurulan noktaya ateş edildiğinde patlama oluşturur.",
        extra_row_apply<extras::ExplosiveAmmo>, nullptr, extra_row_value<extras::ExplosiveAmmo>, nullptr, nullptr},
    {"Tek atışta öldürme", "Nişan alınan karakterleri tek atışta öldürür.",
        extra_row_apply<extras::OneShotKill>, nullptr, extra_row_value<extras::OneShotKill>, nullptr, nullptr},
    {"Aranma modu", wanted_descriptions[0], wanted_activate, wanted_adjust, wanted_value, wanted_describe, nullptr},
    {"Para ekle", "Seçtiğin tutarı nakde ekler. Görevler aşırı yüksek tutarları reddedebilir.", money_activate,
        money_adjust, money_value, nullptr, nullptr},
    {"Bankaya para ekle", "Seçtiğin tutarı banka hesabına ekler.", bank_activate,
        bank_adjust, bank_value, nullptr, nullptr},
    {"Depoya para ekle", "Seçtiğin tutarı ev içi depoya (stash) ekler.", stash_activate,
        stash_adjust, stash_value, nullptr, nullptr},
    {"Silah ver", "Seçtiğin silahı verir. Shift ile listede onar onar ilerlersin.", weapon_activate,
        weapon_adjust, weapon_value, nullptr, nullptr},
    {"Eşya ver", "Seçili eşyadan bir adet envantere eklemeyi dener.", supply_activate<supplies>, supply_adjust<supplies>, supply_value<supplies>, nullptr, nullptr},
    {"Ekipman ver", "Seçili ekipmanı envantere eklemeyi dener.", supply_activate<equipment>, supply_adjust<equipment>, supply_value<equipment>, nullptr, nullptr},
    {"Konumu kaydet", "Sağ/sol ile yuva seç. Enter ile konumu bu oturum için kaydet.", save_spot, select_slot, slot_name, nullptr, nullptr},
    {"Kayıtlı konuma git", "Yaya durumdayken seçili yuvadaki konuma gider.", return_to_slot, select_slot, slot_name, nullptr, nullptr},
    {"Işınlanmayı geri al", "Harita işareti, kayıtlı konum veya Skyfall ile taşınmadan önceki yerine döner.", undo_teleport, nullptr, nullptr, nullptr, nullptr},
    {"Skyfall", "Yaya durumdayken 100 metreden düşersin. Düşme hasarı geçerlidir.", skyfall, nullptr, nullptr, nullptr, nullptr},
    {"Saati ayarla", "Oyun saatini seçtiğin saate getirir.", time_activate, time_adjust, time_value, nullptr, nullptr},
};

constexpr const char* page_names[] = {"Ana menü", "Hareket", "Araç", "Oyuncu", "Dünya", "Ayarlar"};
constexpr const char* home_binding_ids[]={
    "action.heal","action.restore_stamina","action.refill_focus","action.focus_lock","action.stamina_lock",
    "action.waypoint","action.god","action.ammo","action.jam","action.explosive_ammo","action.one_shot_kill",
    "action.wanted_mode","action.money","action.bank","action.stash",
    "action.give_weapon","action.give_item","action.give_equipment","action.save_position",
    "action.load_position","action.undo_teleport","action.skyfall","action.set_time",
};
static_assert(std::size(home_binding_ids)==std::size(rows));
std::array<ExtraRow, extras::Count> extra_rows{};
int pending_extra = -1;
int extra_control(int operation, int id=0, int option=0) {
    using Control = int (*)(int,int,int);
    static Control control = nullptr;
    if (!control) {
        HMODULE m = GetModuleHandleW(L"PlayerVitals.dll");
        if (m) control = reinterpret_cast<Control>(GetProcAddress(m,"extraControl"));
    }
    return control ? control(operation,id,option) : 0;
}
int submit_extra(int action,int option,bool toggle=false) {
    if (extra_control(extras::tagged_results,0,1)==1)
        return extra_control(extras::submit_action,action,toggle ? extras::toggle_at_execution : option);
    const int result=extra_control(0,action,option);
    if(result) pending_extra=action;
    return result;
}
void VICTORY_MOD_CALL page_adjust(void*,int direction,int,int) {
    const int pages=settings_available ? extras::PageCount : extras::Settings;
    current_page = (current_page + direction + pages) % pages;
}
void VICTORY_MOD_CALL page_next(void*) { page_adjust(nullptr,1,0,0); }
void VICTORY_MOD_CALL page_value(void*,char* out,size_t n){ local_format(out,n,"< %s >",page_names[current_page]); }
int VICTORY_MOD_CALL main_visible(void* u){
    const auto* entry=static_cast<const row*>(u);
    return current_page==extras::Home && (!entry->visible || entry->visible(nullptr));
}
struct WantedReset {
    int target = -1;
    victory_wanted_mode previous = VICTORY_WANTED_NORMAL;
    ULONGLONG started = 0;
} wanted_reset;
bool finish_wanted_reset() {
    if (wanted_reset.target < 0) return true;
    const bool owned = game->wanted_mode() == VICTORY_WANTED_NEVER;
    bool restored = owned && game->set_wanted_mode(wanted_reset.previous) == VICTORY_GAME_OK;
    wanted_reset = {};
    return restored;
}
void update_wanted_reset() {
    if (wanted_reset.target < 0) return;
    if (game->wanted_mode() != VICTORY_WANTED_NEVER) {
        wanted_reset = {};
        set_status(VICTORY_MENU_INFO,"Aranma modu değişti. İşlem iptal edildi");
        return;
    }
    victory_wanted_status status{};
    if (game->wanted_status(&status) == VICTORY_GAME_OK && !status.police_engaged && status.level==0 && status.score==0) {
        int target=wanted_reset.target;
        if (!finish_wanted_reset()) {set_status(VICTORY_MENU_BAD,"Önceki aranma modu geri yüklenemedi");return;}
        if (target==0) {set_status(VICTORY_MENU_GOOD,"Kovalamaca bitti: 0 yıldız");return;}
        if (submit_extra(extras::Stars,target)!=1)
            set_status(VICTORY_MENU_BAD,"Kovalamaca bitti ancak %d yıldız istenemedi",target);
    } else if (GetTickCount64()-wanted_reset.started >= 10000) {
        bool restored=finish_wanted_reset();
        set_status(VICTORY_MENU_BAD,restored ? "Kovalamaca oyunda hâlâ sürüyor" : "Önceki aranma modu geri yüklenemedi");
    }
}
void VICTORY_MOD_CALL extra_apply(void* u) {
    auto& state=*static_cast<ExtraRow*>(u);
    if(state.id==extras::Stars && wanted_reset.target>=0) { set_status(VICTORY_MENU_INFO,"Önceki işlem sürüyor"); return; }
    const auto& spec=extras::features[state.id];
    int option=spec.toggle ? !extra_control(1,state.id) : state.choice;
    if (state.id == extras::Launch) {
        victory_vec3 target{};
        if (game->player_position(&target) != VICTORY_GAME_OK || !std::isfinite(target.z)) {
            set_status(VICTORY_MENU_BAD, "Karakterin konumu alınamadı");
            return;
        }
        target.z += 25.f;
        move_to(target);
        return;
    }
    if (state.id == extras::Clock || state.id == extras::ShiftClock) {
        uint32_t hour = 0, minute = 0;
        if (game->world_time(&hour, &minute) != VICTORY_GAME_OK || hour > 23 || minute > 59) {
            set_status(VICTORY_MENU_BAD, "Oyun saatine erişilemiyor");
            return;
        }
        constexpr uint32_t presets[] = {6, 12, 19, 0};
        if (state.id == extras::Clock) { hour = presets[option]; minute = 0; }
        else hour = (hour + (option ? 23 : 1)) % 24;
        uint32_t actual = 24;
        if (game->set_world_time(hour, minute) == VICTORY_GAME_OK &&
            game->world_time(&actual, nullptr) == VICTORY_GAME_OK && actual == hour) {
            world_hour = static_cast<int>(hour);
            set_status(VICTORY_MENU_GOOD, "Saat %02u:%02u olarak ayarlandı", hour, minute);
        } else set_status(VICTORY_MENU_BAD, "Saat değişikliği doğrulanamadı");
        return;
    }
    if (state.id == extras::Stars && option && game->wanted_mode() == VICTORY_WANTED_NEVER) {
        set_status(VICTORY_MENU_BAD, "Önce aranma modunu Normal olarak ayarla");
        return;
    }
    if (state.id == extras::Stars) {
        victory_wanted_status status{};
        if (game->wanted_status(&status)!=VICTORY_GAME_OK) {
            set_status(VICTORY_MENU_BAD,"Aranma seviyesi alınamadı");return;
        }
        if (status.level>option || (!option && (status.police_engaged || status.score))) {
            auto previous=game->wanted_mode();
            if(game->set_wanted_mode(VICTORY_WANTED_NEVER)!=VICTORY_GAME_OK){
                set_status(VICTORY_MENU_BAD,"Kovalamaca sonlandırılamadı");return;
            }
            wanted_reset={option,previous,GetTickCount64()};
            set_status(VICTORY_MENU_INFO,"%d yıldız ayarlanmadan önce kovalamaca bitiriliyor",option);
            return;
        }
        if(status.level==option){set_status(VICTORY_MENU_INFO,"Zaten %d yıldız var",option);return;}
    }
    const int accepted=submit_extra(state.id,option,spec.toggle);
    if(accepted!=1) {
        set_status(accepted==extras::duplicate_request ? VICTORY_MENU_INFO : VICTORY_MENU_BAD,
            accepted==extras::duplicate_request ? "Aynı komut zaten sırada" :
            accepted==extras::queue_full ? "Komut kuyruğu dolu. Bekleyen isteklerin bitmesini bekle" :
            "Hikâye karakterinin ve oyuncu modülünün hazır olmasını bekle");
        return;
    }
    const bool show_choice=spec.count && !spec.toggle;
    set_status(VICTORY_MENU_INFO,"%s için istek gönderildi%s%s", spec.label, show_choice ? " - " : "", show_choice ? spec.choices[option] : "");
}
void VICTORY_MOD_CALL extra_adjust(void* u,int dir,int,int) {
    auto& state=*static_cast<ExtraRow*>(u);
    const auto& spec=extras::features[state.id];
    if(!spec.toggle && spec.count>1) state.choice=(state.choice+dir+spec.count)%spec.count;
}
void VICTORY_MOD_CALL extra_value(void* u,char* out,size_t n) {
    auto& state=*static_cast<ExtraRow*>(u);
    const auto& spec=extras::features[state.id];
    if (state.id==extras::SelectVehicleTarget) {
        const int mode=extra_control(3,0);
        const auto model=static_cast<uint32_t>(extra_control(3,1));
        const char* name=mode==1 ? vehicle_display_name(model) : nullptr;
        if (name) local_format(out,n,"%s",name);
        else if (mode==1 && model) local_format(out,n,"Araç %08X",model);
        else local_format(out,n,"%s",mode==2 ? "Hedef yok" : "Otomatik");
        return;
    }
    if(spec.count)local_format(out,n,spec.toggle ? "%s" : "< %s >",spec.choices[spec.toggle ? !!extra_control(1,state.id) : state.choice]);
}
const char* VICTORY_MOD_CALL vehicle_target_description(void*) {
    const int mode=extra_control(3,0);
    if (mode==0) return "Aracı ekranın ortasına al, ardından bu satırı uygula.";
    if (mode!=1) return "Geçerli hedef yok. Tekrar seç veya hedefi bırak.";
    static char description[192];
    const int lock=extra_control(3,2), alarm=extra_control(3,3), tracker=extra_control(3,4);
    const int ignition=extra_control(3,5);
    local_format(description,sizeof(description),"Kapı %s   Marş %s   Alarm %s   Takip %s",
        lock<0 ? "belirsiz" : (lock ? "kilitli" : "açık"),
        ignition<0 ? "belirsiz" : (ignition ? "kilitli" : "açık"),
        alarm<0 ? "belirsiz" : (alarm ? "çalıyor" : "sessiz"),
        tracker<0 ? "belirsiz" : (tracker ? "var" : "yok"));
    return description;
}

int VICTORY_MOD_CALL extra_visible(void* u) {
    return extras::features[static_cast<ExtraRow*>(u)->id].page==current_page;
}
void update_extra_result() {
    const bool tagged=extra_control(extras::tagged_results,0,1)==1;
    const int reply=extra_control(tagged ? extras::tagged_results : 2);
    if(!reply) return;
    const int action=tagged ? reply/256-1 : std::exchange(pending_extra,-1);
    const int result=tagged ? reply%256-128 : reply;
    if (result==extras::Nearest+1) {
        set_status(VICTORY_MENU_GOOD,"Sürücü koltuğuna bindin");
        return;
    }
    if (result==extras::SelectVehicleTarget+1 || result==extras::ClearVehicleTarget+1) {
        set_status(VICTORY_MENU_GOOD,result==extras::SelectVehicleTarget+1 ?
            "Araç hedefi seçildi" : "Araç hedefi bırakıldı");
        return;
    }
    if (result==extras::DisableAlarm+1) {
        set_status(VICTORY_MENU_GOOD,"Araç alarmı şu anda çalmıyor");
        return;
    }
    if (result==extras::RemoveTracker+1) {
        set_status(VICTORY_MENU_GOOD,"Takip cihazı kaldırıldı");
        return;
    }
    if(result==extras::CarJump+1) {
        set_status(VICTORY_MENU_GOOD,"Aracın yukarı hızı arttı");
        return;
    }
    if(action==extras::CarJump && result==extras::jump_speed_limit) {
        set_status(VICTORY_MENU_INFO,"Araç zıplama hızı sınırında");
        return;
    }
    if(result>0 && result<=extras::Count){set_status(VICTORY_MENU_INFO,"%s: komut işlendi",extras::features[result-1].label);return;}
    if (action==extras::RemoveTracker && result==-10) {
        set_status(VICTORY_MENU_INFO,"Araçta takip cihazı bulunamadı");
        return;
    }
    if (result==extras::partial_vitals && action==extras::AllVitals) {
        set_status(VICTORY_MENU_INFO,"Bazı değerler dolduruldu. Diğerleri doğrulanamadı");
        return;
    }
    const char* why=result==-2?"Önce bir araca bin":result==-3?"Önce araçtan in":result==-4?"Diğer ana karaktere ulaşılamıyor":
        result==-9?"Oyun beklenirken isteğin süresi doldu":result==-7?"Değişiklik oyunda doğrulanamadı":
        result==-5?(extras::vehicle_access_enabled ? "50 metre içinde sürücü koltuğu boş araç bulunamadı" : "Yakında araç yok"):result==-11?"Bu takip cihazı sökülemiyor":
        result==-12?"Takip cihazının türü doğrulanamadı":result==-13?"Kapı veya motor kilidi açılamadı":
        result==-15?"Kameranın önünde doğrudan görünen araç bulunamadı":
        result==-16?"Araç hedefi artık geçerli değil. Tekrar seç veya hedefi bırak":
        result==-14?"Sürücü koltuğu artık boş değil":result==-1?"Karakter hazır değil":"Bu işlem şu anda kullanılamıyor";
    if (tagged && action>=0 && action<extras::Count)
        set_status(VICTORY_MENU_BAD,"%s: %s",extras::features[action].label,why);
    else set_status(VICTORY_MENU_BAD,"%s",why);
}

void VICTORY_MOD_CALL on_load(const victory_mod_host_api* host) {
    host_api = host;
    game = victory_mod_game(host);
    menu = victory_mod_menu(host);
    if (!game || !menu) {
        host->log(VICTORY_MOD_LOG_ERROR,
            "GTA 6 Vice Trainer için gta6-mod-sdk.dll dosyasını güncelle");
        return;
    }
    settings_available=menu->struct_size>=offsetof(victory_menu_api,add_settings)+sizeof(menu->add_settings) && menu->add_settings;
    current_page=extras::Home;
    menu->add_info(wallet_line, nullptr);
    menu->add_info(position_line, nullptr);
    menu->add_info(vehicle_stats_line, nullptr);
    victory_menu_item section{};
    section.struct_size=sizeof(section); section.label="Kategori";
    section.description="Sağ/sol ile kategori değiştir. Enter sonraki kategoriyi açar.";
    section.on_activate=page_next; section.on_adjust=page_adjust; section.value=page_value;
    section.tab_names=page_names;
    section.tab_count=settings_available ? extras::PageCount : extras::Settings;
    section.active_tab=&current_page;
    menu->add_item(&section);
    for (const row& entry : rows) {
        victory_menu_item item{};
        item.struct_size = sizeof(item);
        item.label = entry.label;
        item.description = entry.description;
        item.on_activate = entry.on_activate;
        item.on_adjust = entry.on_adjust;
        item.value = entry.value;
        item.describe = entry.describe;
        item.visible = main_visible;
        item.user = const_cast<row*>(&entry);
        item.binding_id=home_binding_ids[&entry-rows];
        menu->add_item(&item);
    }
    for(int order=0;order<extras::Count;++order) {
        const int i=order<2 ? extras::SelectVehicleTarget+order : order-2;
        if (!extras::vehicle_access_enabled && i==extras::RemoveTracker) continue;
        bool startsAtNormal = i==extras::Run || i==extras::Weather || i==extras::Slow || i==extras::Gravity ||
            i==extras::Traffic || i==extras::Peds;
        auto& state=extra_rows[i];state={i,startsAtNormal ? 1 : 0};
        const auto& spec=extras::features[i];
        if (spec.page == extras::Home) continue;
        victory_menu_item item{};item.struct_size=sizeof(item);
        item.label=spec.label;item.description=spec.description;item.user=&state;
        item.visible=extra_visible;item.on_activate=extra_apply;item.on_adjust=(!spec.toggle && spec.count>1) ? extra_adjust : nullptr;item.value=extra_value;
        const auto binding="action.extra."+std::to_string(i);
        item.binding_id=binding.c_str();
        if (i==extras::SelectVehicleTarget) item.describe=vehicle_target_description;
        menu->add_item(&item);
        if (i==extras::ClearVehicleTarget) {
            victory_menu_item cat_item{}; cat_item.struct_size = sizeof(cat_item);
            cat_item.label = "Araç sınıfı";
            cat_item.description = "Çağrılacak araç listesini kategoriye göre filtreler.";
            cat_item.on_adjust = spawn_category_adjust;
            cat_item.value = spawn_category_value;
            cat_item.visible = spawn_category_visible;
            cat_item.binding_id = "action.vehicle_spawn_category";
            menu->add_item(&cat_item);

            victory_menu_item spawn_item{}; spawn_item.struct_size = sizeof(spawn_item);
            spawn_item.label = "Araç çağır";
            spawn_item.description = "Seçili aracı önünde oluşturur. Shift ile listede onar onar ilerlersin.";
            spawn_item.on_activate = spawn_activate;
            spawn_item.on_adjust = spawn_adjust;
            spawn_item.value = spawn_value;
            spawn_item.describe = spawn_describe;
            spawn_item.visible = spawn_visible;
            spawn_item.binding_id = "action.spawn_vehicle";
            menu->add_item(&spawn_item);

            victory_menu_item enter_item{}; enter_item.struct_size = sizeof(enter_item);
            enter_item.label = "Çağrılan araca bin";
            enter_item.description = "Araç oluşturulduğunda sürücü koltuğuna otomatik geçer.";
            enter_item.on_activate = spawn_enter_activate;
            enter_item.value = spawn_enter_value;
            enter_item.visible = spawn_enter_visible;
            enter_item.binding_id = "action.vehicle_spawn_enter";
            menu->add_item(&enter_item);
        }
    }
    if(settings_available) menu->add_settings(&current_page,extras::Settings);
    char line[96];
    local_format(line, sizeof(line), "GTA 6 Vice Trainer %s yüklendi. F5 ile aç veya kapat", mod_version);
    host->log(VICTORY_MOD_LOG_INFO, line);
}

void VICTORY_MOD_CALL on_frame(const victory_mod_frame* frame) {
    if (!game || !menu) {
        frame->draw_text(24.0f, 24.0f, 20.0f, 0xFF7A7AFF, local_text("GTA 6 Vice Trainer için daha yeni bir SDK gerekiyor"));
        return;
    }
    const float delta = frame->delta_seconds;
    if (const int done = vitals(5)) {
        set_status(done < 0 ? VICTORY_MENU_BAD : VICTORY_MENU_GOOD,
            done == 7 ? "Odak arttı" : done == -7 ? "Odak artışı doğrulanamadı. Yeteneğin hikâyede açık olması gerekiyor" :
            done == 1 ? "Can dolduruldu" : done == 2 ? "Dayanıklılık yenilendi" : "İşlem bu karaktere uygulanamadı");
    }
    static int last_spam_protection = -1;
    const int current_spam_protection = spam_protection_on() ? 1 : 0;
    if (current_spam_protection != last_spam_protection && extra_control(4, current_spam_protection)) {
        last_spam_protection = current_spam_protection;
    }
    update_extra_result();
    update_wanted_reset();
    update_weapon_give(delta);
    update_waypoint_teleport(delta);
    update_supply(delta);
    update_spawn();
    if (!world_hour_read) { // start the Set time row at the game's own hour
        uint32_t hour = 0;
        if (game->world_time(&hour, nullptr) == VICTORY_GAME_OK && hour < 24) {
            world_hour = static_cast<int>(hour);
            world_hour_read = true;
        }
    }
    if (!menu->is_open()) {
        info_timer = 0.0f;
        return;
    }
    info_timer -= delta;
    if (info_timer <= 0.0f) {
        info_timer = 0.5f;
        refresh_info();
    }
    if (game->available(VICTORY_GAME_FEATURE_VEHICLES)) {
        models_timer -= delta;
        if (models_timer <= 0.0f) {
            models_timer = 2.0f;
            refresh_models();
        }
    }
}

void VICTORY_MOD_CALL on_unload() {
    if (focus_lock_state() > 0 && game->set_focus_lock) game->set_focus_lock(0);
    if(game)finish_wanted_reset();
    vitals(6);
    if (host_api) {
        host_api->log(VICTORY_MOD_LOG_INFO, "GTA 6 Vice Trainer kapatıldı");
    }
    host_api = nullptr;
}

const victory_mod_descriptor descriptor = {
    sizeof(victory_mod_descriptor),
    VICTORY_MOD_SDK_ABI_VERSION,
    "GTA 6 Vice Trainer",
    mod_version,
    on_load,
    on_frame,
    on_unload,
};

} // namespace

VICTORY_MOD_EXPORT const victory_mod_descriptor* VICTORY_MOD_CALL victory_mod_query() {
    return &descriptor;
}
