#define VICEHOOK_BUILDING
#include "../sdk/inc/natives.h"
#include "core.h"
#include <atomic>
#include <cmath>
#include <algorithm>
#include <array>
#include <cstdio>
#include <mutex>
#include <vector>

// Only the script fiber touches player state. The menu thread queues a single action.
namespace {
std::atomic<int> request{0}, result{0};
std::atomic<bool> ready{false}, endless{false};
std::atomic<bool> healthAvailable{false}, staminaAvailable{false};
}
#include "vehicle_access.inc"
#include "vehicle_spawn.inc"
#include "extras.inc"
#include "restore_stamina.inc"

namespace {
std::atomic<uint32_t> hand_request{}, item_request{}, item_watch_type{};
std::atomic<int> item_result{}, item_watch_count{-1};
std::atomic<ULONGLONG> item_deadline{}, hand_deadline{};
std::atomic<uint32_t> equipped_query{};
}
extern "C" __declspec(dllexport) int inventoryControl(int action, uint32_t type) {
    if (action==2) {
        if (GetTickCount64()>item_deadline && item_request.exchange(0)) return -1;
        return item_result.exchange(0);
    }
    if (action==3) {
        return ready && type && equipped_query.load()==type ? 1 : 0;
    }
    if (action==4) {
        if (!ready || !type) {
            item_watch_type.store(0);
            item_watch_count.store(-1);
            return -1;
        }
        if (item_watch_type.exchange(type)!=type) item_watch_count.store(-1);
        return item_watch_count.load();
    }
    if (!ready || !type || (action!=0 && action!=1)) return 0;
    if (action==0) {
        equipped_query=0;
        hand_deadline=GetTickCount64()+2500;
        hand_request.store(type);
        return 1;
    }
    if (item_request.load()) return 0;
    item_deadline=GetTickCount64()+5000;
    item_result=0;
    uint32_t empty=0;
    return item_request.compare_exchange_strong(empty,type);
}
extern "C" __declspec(dllexport) int vitalsControl(int action) {
    if (action == 0) return ready.load();
    if (action == 4) return endless.load();
    if (action == 5) return result.exchange(0);
    if (action == 6) { vehicle_spawn::release(); extension::releaseRun=true; endless = false; request = 0; result = 0; return 1; }
    if (action == 3 && endless.load()) { endless = false; return 1; }
    if (!ready.load()) return 0;
    if ((action == 1 && !healthAvailable) ||
        ((action == 2 || action == 3) && !staminaAvailable)) return 0;
    if (action == 3) { endless = true; return 1; }
    if (action == 8) return nativeExists(0x8C63A2329E25363Cull) &&
        nativeExists(0xCB46515410D66217ull) && nativeExists(0xA062B76B21937A68ull);
    int idle = 0;
    return (action == 1 || action == 2 || action == 7) && request.compare_exchange_strong(idle, action);
}

extern "C" __declspec(dllexport) int vehicleSpawnControl(int op, int arg1, int arg2) {
    return vehicle_spawn::control(op, arg1, arg2);
}

extern "C" __declspec(dllexport) int vehicleSpawnInfo(
    int category, int index, uint64_t* out_model, char* out_display, int display_cap,
    char* out_internal, int internal_cap) {
    return vehicle_spawn::info_for(category, index, out_model, out_display, display_cap,
        out_internal, internal_cap) ? 1 : 0;
}

extern "C" __declspec(dllexport) int vehicleSpawnStats(int* max_speed_kmh, int* body_pct) {
    return vehicle_spawn::live_stats(max_speed_kmh, body_pct);
}

namespace {
bool refill_focus(Ped ped) {
    bool increased = false;
    for (int ability : {0, 1}) {
        if (!PLAYER::IS_SPECIAL_ABILITY_ENABLED(ped, ability)) continue;
        const float before = PLAYER::VI_GET_PLAYER_SPECIAL_ABILITY_AMOUNT(ped, ability);
        if (!std::isfinite(before) || before < 0.0f) continue;
        PLAYER::VI_CHARGE_SPECIAL_ABILITY(ped, ability, 1.0f, FALSE, FALSE);
        const float after = PLAYER::VI_GET_PLAYER_SPECIAL_ABILITY_AMOUNT(ped, ability);
        increased |= std::isfinite(after) && after > before;
    }
    return increased;
}
}

void runVitals() {
    if (!nativeExists(0x6471F11FF69D8A77ull)) {
        logLine("Game actions unavailable: local player native missing");
        return;
    }
    healthAvailable=nativeExists(0x92E8F3C3EA28A89Full) && nativeExists(0x742054EA53D89812ull) &&
        nativeExists(0x158C3F087DC97878ull);
    staminaAvailable=nativeExists(0x49EC11AA34BD501Dull) && nativeExists(0x76C5574A88A5E358ull) &&
        nativeExists(0x76405DE098A97F2Full);
    bool announced = false;
    for (;;) {
        const Ped ped = PLAYER::PLAYER_PED_ID();
        ready = ped.valid();
        if (ready && !announced) { logLine("Vitals active: local player available"); announced = true; }
        const int action = request.exchange(0);
        if (!ped.valid()) {
            if (action) result = action == 7 ? -7 : -1;
        } else {
            if (action == 7) result = vitalsControl(8) && refill_focus(ped) ? 7 : -7;
            if (action == 1) {
                const auto before=nativeFailureCount();
                const int max = ENTITY::GET_ENTITY_MAX_HEALTH(ped, FALSE);
                if (max > 0 && ENTITY::GET_ENTITY_HEALTH(ped) > 0 && nativeFailureCount()==before) {
                    ENTITY::SET_ENTITY_HEALTH(ped, max, Entity{}, FALSE, FALSE);
                    result = ENTITY::GET_ENTITY_HEALTH(ped) >= max && nativeFailureCount()==before ? 1 : -1;
                } else result = -1;
            }
            if (action == 2 || endless.load()) {
                const bool restored=restoreStamina(ped);
                if (!restored) {
                    endless = false;
                    if (action == 2) result = -1;
                } else if (action == 2) result = 2;
            }
        }
        if (auto type=hand_request.load()) {
            if (GetTickCount64()>hand_deadline || !ped.valid()) {
                hand_request.compare_exchange_strong(type,0);
            } else {
                Hash current=0;
                const bool in_hand=nativeExists(0x465FE2ABC5781BB4ull) &&
                    WEAPON::GET_CURRENT_PED_WEAPON(ped,reinterpret_cast<Any>(&current),0,FALSE) && current==type;
                if (in_hand) {
                    hand_request.compare_exchange_strong(type,0);
                } else if (nativeExists(0x770BD74372134FD0ull) && nativeExists(0xAB6883F352096D4Dull) &&
                    WEAPON::HAS_PED_GOT_WEAPON(ped,type,0,FALSE)) {
                    WEAPON::SET_CURRENT_PED_WEAPON(ped,type,TRUE,0,FALSE,FALSE,4);
                    Hash after=0;
                    if (nativeExists(0x465FE2ABC5781BB4ull) &&
                        WEAPON::GET_CURRENT_PED_WEAPON(ped,reinterpret_cast<Any>(&after),0,FALSE) && after==type) {
                        hand_request.compare_exchange_strong(type,0);
                    } else {
                        WEAPON::SET_CURRENT_PED_WEAPON(ped,type,TRUE,0,FALSE,FALSE,0);
                    }
                }
            }
        }
        Hash current=0;
        if (ped.valid() && nativeExists(0x465FE2ABC5781BB4ull)) {
            const auto before=nativeFailureCount();
            if (!WEAPON::GET_CURRENT_PED_WEAPON(ped,reinterpret_cast<Any>(&current),0,FALSE) ||
                nativeFailureCount()!=before) current=0;
        }
        equipped_query=current;
        if (auto watch_type=item_watch_type.load()) {
            int count=-1;
            if (ped.valid() && nativeExists(0x5C09919CEC2DCB5Dull) && nativeExists(0x0368842118780FA2ull)) {
                const auto before=nativeFailureCount();
                const int inv_id=INVENTORY::_INVENTORY_GET_INVENTORY_ID_FROM_PED(ped);
                if (inv_id!=0 && nativeFailureCount()==before) {
                    const int qty=INVENTORY::_INVENTORY_GET_INVENTORY_ITEM_COUNT_WITH_ITEMID(inv_id,watch_type,FALSE);
                    if (qty>=0 && nativeFailureCount()==before) count=qty;
                }
            }
            item_watch_count.store(count);
        }
        if (auto type=item_request.exchange(0)) {
            bool increased=false;
            if (GetTickCount64()<=item_deadline && ped.valid() && nativeExists(0xAA86B93EC62DDFCEull) && nativeExists(0xEE189281A02E1E0Full)) {
                const int before=WEAPON::GET_PED_AMMO_BY_TYPE(ped,type);
                if (before>=0 && before<INT_MAX) {
                    for (uint32_t reason : {0xE4DF46D5u, 0u, 0x3B8F078Au}) {
                        WEAPON::SET_PED_AMMO_BY_TYPE(ped,type,before+1,reason);
                        if (WEAPON::GET_PED_AMMO_BY_TYPE(ped,type)>before) { increased=true; break; }
                    }
                }
            }
            item_result=increased ? 1 : -1;
        }
        extension::tick(ped);
        vehicle_spawn::tick(ped,
            vehicle_target::explicit_selection ? vehicle_target::selected.vehicle : Entity{});
        WAIT(0);
    }
}
