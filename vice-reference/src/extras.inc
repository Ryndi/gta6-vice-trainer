#include "../../cheat-source/src/extras_catalog.h"
#include <array>
#include <cmath>
#include <cctype>
#include <deque>
#include <mutex>
#include <algorithm>
#include "vehicle_target.inc"

namespace extension {
using namespace extras;
constexpr int idle = -1;
constexpr ULONGLONG maxQueueAgeMs = 5000;
constexpr size_t maxQueueSize = 32;
constexpr size_t maxResults = 128;
struct QueuedAction {
    int encoded = idle;
    ULONGLONG queuedAt = 0;
};
std::deque<QueuedAction> commandQueue;
std::deque<int> completedActions;
std::mutex commandMutex;
std::atomic<bool> spamProtection{true};

int enqueueAction(int encoded) {
    std::lock_guard<std::mutex> lock(commandMutex);
    if (commandQueue.size() >= maxQueueSize || completedActions.size()+commandQueue.size() >= maxResults-1)
        return queue_full;
    if (spamProtection.load(std::memory_order_relaxed)) {
        for (const auto& entry : commandQueue) {
            if (entry.encoded == encoded) return duplicate_request;
        }
    }
    commandQueue.push_back({encoded, GetTickCount64()});
    return 1;
}
void completeAction(int id,int result) {
    std::lock_guard<std::mutex> lock(commandMutex);
    completedActions.push_back((id+1)*256+128+result);
}
int nextResult(bool tagged) {
    std::lock_guard<std::mutex> lock(commandMutex);
    int value=0;
    if (!completedActions.empty()) {
        value=completedActions.front();
        completedActions.pop_front();
    } else if (!commandQueue.empty() && GetTickCount64()-commandQueue.front().queuedAt>=maxQueueAgeMs) {
        value=(commandQueue.front().encoded/16+1)*256+128-9;
        commandQueue.pop_front();
    }
    return !tagged && value ? value%256-128 : value;
}
QueuedAction takeAction() {
    std::lock_guard<std::mutex> lock(commandMutex);
    if (commandQueue.empty()) return {};
    auto next = commandQueue.front();
    commandQueue.pop_front();
    return next;
}
std::atomic<int> activeOptions[Count]{};
bool lastJump = false;
Ped lastPed{};
Ped runOwner{};
Entity noclipEntity{};
ULONGLONG noclipLastTick = 0;
vehicle_target::Target nitroTarget{};
struct ShotProbe { int handle = 0; uint32_t frames = 0; Ped ped{}; } shotProbe{};
ULONGLONG lastShotProbeAt = 0;
std::atomic<bool> releaseRun{false};

void releaseNoclip() {
    if (noclipEntity.valid() && ENTITY::DOES_ENTITY_EXIST(noclipEntity)) {
        ENTITY::FREEZE_ENTITY_POSITION(noclipEntity, FALSE);
        ENTITY::SET_ENTITY_COLLISION(noclipEntity, TRUE, TRUE, FALSE);
    }
    noclipEntity = {};
    noclipLastTick = 0;
}

void releaseRunOverride() {
    if(runOwner.valid()) {
        vehicle_access::set_run_multiplier(runOwner,1.f);
        if(ENTITY::DOES_ENTITY_EXIST(runOwner)) PED::SET_PED_MOVE_RATE_OVERRIDE(runOwner,1.f);
    }
    runOwner={};
}
ULONGLONG lastRepair = 0;
constexpr float rates[] = {1.f,1.5f,2.f,3.f};
constexpr float speeds[] = {1.f,.75f,.5f,.25f};
constexpr float densities[] = {1.f,0.f,.25f,.5f,1.5f,2.f};

unsigned gameHash(const char* name) {
    unsigned h=0;
    while (*name) { h+=std::tolower(static_cast<unsigned char>(*name++)); h+=h<<10; h^=h>>6; }
    h+=h<<3; h^=h>>11; return h+(h<<15);
}
void push(Entity e,float forward,float up) {
    Vector3 f=ENTITY::GET_ENTITY_FORWARD_VECTOR(e);
    ENTITY::SET_ENTITY_VELOCITY(e,{f.x*forward,f.y*forward,up,0});
}
void move(Entity e,Vector3 pos) { ENTITY::SET_ENTITY_COORDS(e,pos,FALSE,FALSE,FALSE,FALSE,-1.f); }
void repair(::Vehicle v) {
    VEHICLE::SET_VEHICLE_FIXED(v);
    VEHICLE::SET_VEHICLE_ENGINE_HEALTH(v,1000.f);
    VEHICLE::SET_VEHICLE_BODY_HEALTH(v,1000.f);
    VEHICLE::SET_VEHICLE_PETROL_TANK_HEALTH(v,1000.f);
}
constexpr const char* weatherTypes[] = {"","sunny","am_clear","highpressure","am_mixed","fog","am_fog","am_heavyrain","am_thunder_storm","am_thunder_lightning_au","am_tropical_storm","hurricane"};
bool finitePosition(Vector3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
constexpr int deferred = -8;
constexpr float carJumpImpulse = 14.f, carJumpMaxSpeed = 48.f;
struct PendingCheck {
    Id id=Count;
    int option=0;
    Ped player{};
    Entity target{};
    Vector3 destination{};
    ULONGLONG started=0;
    bool retried=false;
    uint32_t vehicle_handle=0;
    int probe=0;
    bool camera_targeted=false;
} pending;
int observeLater(Id id,int option,Ped p,Entity target={},Vector3 dest={}) {
    pending={id,option,p,target,dest,GetTickCount64(),false};
    return deferred;
}
int checkEffect(Ped p) {
    const auto& c=pending;
    const auto now=GetTickCount64();
    if (!p.valid() || p!=c.player) {
        if (c.id==SelectVehicleTarget) vehicle_target::retire(c.probe,now);
        return -1;
    }
    const auto elapsed=now-c.started;
    if (c.id==SelectVehicleTarget) {
        bool waiting=false;
        const int outcome=vehicle_target::poll(c.probe,p,waiting,elapsed<1500);
        if (waiting) {
            if (elapsed<1500) return deferred;
            vehicle_target::retire(c.probe,now);
        }
        if (!waiting && elapsed<1500 && outcome==vehicle_target::no_hit &&
            c.option+1<vehicle_target::sample_count) {
            const int probe=vehicle_target::start_sample(p,c.option+1);
            if (!probe) return -6;
            pending.probe=probe;
            ++pending.option;
            return deferred;
        }
        if (outcome <= 0) vehicle_target::clear(p);
        return outcome>0 ? int(c.id)+1 : outcome;
    }
    if (c.camera_targeted &&
        !vehicle_target::within_reach({c.player,c.target,c.vehicle_handle},p)) return vehicle_target::stale;
    bool matched=false;
    if(c.id==Stars) matched=PLAYER::GET_PLAYER_WANTED_LEVEL(p)==c.option;
    else if(c.id==Weather) {
        const Hash selected=gameHash(weatherTypes[c.option]);
        matched=MISC::GET_NEXT_WEATHER_TYPE_HASH_NAME()==selected;
    } else if (c.id==DisableAlarm) {
        if (!c.camera_targeted && PED::GET_VEHICLE_PED_IS_USING(p,FALSE)!=c.target) return -7;
        matched=!VEHICLE::IS_VEHICLE_ALARM_ACTIVATED(c.target);
    } else if (features[c.id].page==extras::Vehicle) {
        const bool access_check=vehicle_access_enabled &&
            (c.id==Nearest || c.id==Doors || c.id==RemoveTracker);
        if(!access_check && !c.camera_targeted && !ENTITY::DOES_ENTITY_EXIST(c.target))return -7;
        switch(c.id){
        case CarJump: {
            const auto velocity=ENTITY::GET_ENTITY_SPEED_VECTOR(c.target,FALSE);
            if (finitePosition(velocity) && velocity.z>c.destination.z+.5f) return CarJump+1;
            return elapsed>=300 ? -7 : deferred;
        }
        case Repair: {
            const float engine=VEHICLE::GET_VEHICLE_ENGINE_HEALTH(c.target);
            const float body=VEHICLE::GET_VEHICLE_BODY_HEALTH(c.target);
            matched=(engine>=990.f && body>=990.f) || (engine>=0.99f && engine<=1.01f && body>=0.99f && body<=1.01f);
            break;
        }
        case Flip: matched=ENTITY::GET_ENTITY_UPRIGHT_VALUE(c.target)>.85f;break;
        case Stop: matched=ENTITY::GET_ENTITY_SPEED(c.target)<1.f;break;
        case Boost: matched=ENTITY::GET_ENTITY_SPEED(c.target)>c.destination.x+3.f;break;
        case Nearest:
            if (!vehicle_access_enabled) { matched=VEHICLE::GET_PED_IN_VEHICLE_SEAT(c.target,-1)==p; break; }
            [[fallthrough]];
        case Doors: {
            uint32_t handle=0;
            if (!vehicle_access::identity(c.target,handle) || handle!=c.vehicle_handle) return -7;
            vehicle_access::LockState lock{};
            if (!vehicle_access::read_lock(c.target,lock)) return -6;
            if (!vehicle_access::unlocked(lock)) return elapsed>=2000 ? -13 : deferred;
            if (c.id==Doors) { matched=true; break; }
            const auto before=nativeFailureCount();
            const auto driver=VEHICLE::GET_PED_IN_VEHICLE_SEAT(c.target,-1);
            if (nativeFailureCount()!=before) return -6;
            if (driver==p) { matched=true; break; }
            if (!c.retried) {
                if (driver.valid() || !VEHICLE::IS_VEHICLE_SEAT_FREE(c.target,-1)) return -14;
                if (nativeFailureCount()!=before) return -6;
                pending.retried=true;
                pending.started=GetTickCount64();
                PED::SET_PED_INTO_VEHICLE(p,c.target,-1);
                return deferred;
            }
            if (driver.valid()) return -14;
            break;
        }
        case RemoveTracker: {
            if (!c.camera_targeted && PED::GET_VEHICLE_PED_IS_USING(p,FALSE)!=c.target) return -7;
            uint32_t part=0,handle=0;
            const int scan=vehicle_access::read_tracker(c.target,part,handle);
            if (handle!=c.vehicle_handle) return -7;
            if (scan==vehicle_access::no_tracker) { matched=true; break; }
            if (scan!=1) return scan;
            if (part!=static_cast<uint32_t>(c.option)) return -12;
            break;
        }
        default:return -7;
        }
    } else {
        if(!ENTITY::DOES_ENTITY_EXIST(c.target))return -7;
        Vector3 actual=ENTITY::GET_ENTITY_COORDS(c.target,FALSE);
        auto dest=c.destination;
        matched=finitePosition(actual) && std::abs(actual.x-dest.x)<1.5f &&
                std::abs(actual.y-dest.y)<1.5f && std::abs(actual.z-dest.z)<2.5f;
        if(!matched && elapsed>=150 && elapsed<1000 && !c.retried) {
            pending.retried=true;
            ENTITY::SET_ENTITY_COORDS_NO_OFFSET(c.target,dest,FALSE,FALSE,FALSE,-1.f);
        }
    }
    if(matched){
        if(c.id!=RemoveTracker) activeOptions[c.id]=c.option;
        return int(c.id)+1;
    }
    return elapsed>=1500 ? -7 : deferred;
}
// Negative results are shown in the menu. All game calls run on the script fiber.
int apply(Id id,int opt,Ped p) {
    if (id==Nitro && !opt) {
        activeOptions[Nitro]=0;
        nitroTarget={};
        return int(id)+1;
    }
    if (!p.valid()) return -1;
    const auto failuresBefore = nativeFailureCount();
    if ((id==ClearVehicleTarget || id==SelectVehicleTarget) && vehicle_target::auto_repair.vehicle.valid()) {
        activeOptions[AutoRepair]=0;
        vehicle_target::auto_repair={};
    }
    if (id==ClearVehicleTarget) {
        vehicle_target::clear(p);
        return int(id)+1;
    }
    if (id==SelectVehicleTarget) {
        const int probe=vehicle_target::start(p);
        if (!probe) return -6;
        observeLater(id,opt,p);
        pending.probe=probe;
        return deferred;
    }
    bool camera_targeted=features[id].page==extras::Vehicle && vehicle_target::explicit_selection;
    ::Vehicle v{};
    if (camera_targeted && !(id==AutoRepair && !opt)) {
        if (!vehicle_target::within_reach(vehicle_target::selected,p)) {
            const ::Vehicle driving=PED::GET_VEHICLE_PED_IS_USING(p,FALSE);
            if (!driving.valid()) return vehicle_target::stale;
            vehicle_target::clear(p);
            camera_targeted=false;
            v=driving;
        } else {
            v=vehicle_target::selected.vehicle;
        }
    } else if (features[id].page==extras::Vehicle || id==Launch || id==Step || id==Partner) {
        v=PED::GET_VEHICLE_PED_IS_USING(p,FALSE);
    }
    const auto observe_vehicle=[&](Entity target,Vector3 dest=Vector3{}) {
        observeLater(id,opt,p,target,dest);
        if (camera_targeted) {
            pending.camera_targeted=true;
            pending.vehicle_handle=vehicle_target::selected.handle;
        }
        return deferred;
    };
    const bool nearby_unlock=vehicle_access_enabled && id==Doors && opt==3;
    if (vehicle_access_enabled && !camera_targeted && (id==Nearest || (nearby_unlock && !v.valid()))) {
        const Vector3 center=ENTITY::GET_ENTITY_COORDS(p,FALSE);
        Entity candidate{};
        if (!finitePosition(center) || !nativeExists(0x355B131B1FAD3E4Eull) ||
            !vehicle_access::nearest(center,v,candidate)) return -6;
        if (!candidate.valid()) return -5;
        v=candidate;
    }
    if (features[id].page==extras::Vehicle && id!=Nearest && id!=AutoRepair && !v.valid()) return -2;
    if (vehicle_access_enabled && (id==Nearest || nearby_unlock)) {
        uint32_t handle=0;
        if (!vehicle_access::identity(v,handle)) return -6;
        if (id==Nearest) {
            if (!nativeExists(0x61E3F9C208A4F29Dull) || !nativeExists(0x8F49AC9944BF22DDull) ||
                !nativeExists(0x355B131B1FAD3E4Eull)) return -6;
            const auto driver=VEHICLE::GET_PED_IN_VEHICLE_SEAT(v,-1);
            if (nativeFailureCount()!=failuresBefore) return -6;
            if (driver==p) return int(id)+1;
            if (driver.valid() || !VEHICLE::IS_VEHICLE_SEAT_FREE(v,-1)) return -14;
        }
        if (nativeFailureCount()!=failuresBefore || !vehicle_access::unlock(v)) return -6;
        observe_vehicle(v);
        pending.vehicle_handle=handle;
        return deferred;
    }
    if (id==RemoveTracker) {
        if (!vehicle_access_enabled || !nativeExists(0xBAF45734DD937C4Eull)) return -6;
        uint32_t part=0,handle=0;
        const int scan=vehicle_access::read_tracker(v,part,handle);
        if (scan!=1) return scan;
        _UNNAMED::_0xBAF45734DD937C4E(v,static_cast<int32_t>(part));
        observe_vehicle(v);
        pending.option=static_cast<int32_t>(part);
        pending.vehicle_handle=handle;
        return deferred;
    }
    switch(id) {
    case Jump: lastJump=PED::IS_PED_JUMPING(p); break;
    case Run: if(!opt)releaseRunOverride(); break;
    case Launch: if(v.valid()) return -3; push(p,0,25); break;
    case Step: {Entity e=v.valid()?v:p; auto pos=ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(e,{0,5,0,0});
        auto start=ENTITY::GET_ENTITY_COORDS(e,FALSE);
        if(!finitePosition(start) || std::hypot(pos.x-start.x,pos.y-start.y)<2.f || !finitePosition(pos))return -7;
        move(e,pos);return observeLater(id,opt,p,e,pos);}
    case Partner: case Bring: {
        Ped other=PLAYER::VI_GET_SECONDARY_PLAYER_PED();
        if(!other.valid() || other==p)return -4;
        Entity dest=id==Bring?p:other;
        auto pos=ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(dest,{0,2.5f,0,0});
        if(!std::isfinite(pos.x)||!std::isfinite(pos.y)||!std::isfinite(pos.z)||pos.z < -100 || pos.z>3000)return -4;
        Entity target=id==Bring?other:(v.valid()?v:p);move(target,pos);return observeLater(id,opt,p,target,pos);
    }
    case Repair: repair(v);return observe_vehicle(v);
    case Wash: VEHICLE::SET_VEHICLE_DIRT_LEVEL(v,0.f);break;
    case Tyres: for(int i=0;i<8;++i) VEHICLE::SET_VEHICLE_TYRE_FIXED(v,i);break;
    case Flip: {auto rot=ENTITY::GET_ENTITY_ROTATION(v,2); ENTITY::SET_ENTITY_ROTATION(v,{0,0,rot.z,0},2,TRUE);return observe_vehicle(v);}
    case Boost: {PHYSICS::ACTIVATE_PHYSICS(v);if(nativeFailureCount()!=failuresBefore)return -6;float speed=ENTITY::GET_ENTITY_SPEED(v);VEHICLE::SET_VEHICLE_FORWARD_SPEED(v,speed+15.f,FALSE);
        return observe_vehicle(v,{speed,0,0,0});}
    case Stop: VEHICLE::SET_VEHICLE_FORWARD_SPEED(v,0.f,FALSE);
        ENTITY::SET_ENTITY_VELOCITY(v,{0,0,0,0});return observe_vehicle(v);
    case CarJump: {
        if (!nativeExists(0x95BE623A0D24F67Eull)) return -6;
        auto velocity=ENTITY::GET_ENTITY_SPEED_VECTOR(v,FALSE);
        if (!finitePosition(velocity) || nativeFailureCount()!=failuresBefore) return -6;
        if (velocity.z>=carJumpMaxSpeed-1.f) return jump_speed_limit;
        PHYSICS::ACTIVATE_PHYSICS(v);
        if (nativeFailureCount()!=failuresBefore) return -6;
        const float previous=velocity.z;
        velocity.z=(std::min)(carJumpMaxSpeed,(std::max)(0.f,previous)+carJumpImpulse);
        ENTITY::SET_ENTITY_VELOCITY(v,velocity);
        return observe_vehicle(v,{0,0,previous,0});
    }
    case Doors: if(opt==0){for(int i=0;i<6;++i) VEHICLE::SET_VEHICLE_DOOR_OPEN(v,i,FALSE,FALSE);}
        else if(opt==1) VEHICLE::SET_VEHICLE_DOORS_SHUT(v,FALSE);
        else VEHICLE::SET_VEHICLE_DOORS_LOCKED(v,opt==2?2:1);break;
    case Engine: VEHICLE::SET_VEHICLE_ENGINE_ON(v,opt==0,TRUE,FALSE);break;
    case Headlights: VEHICLE::SET_VEHICLE_LIGHTS(v,opt==0?0:(opt==1?3:1));break;
    case AutoRepair:
        vehicle_target::auto_repair=opt && camera_targeted ? vehicle_target::selected : vehicle_target::Target{};
        break;
    case DisableAlarm:
        if (!nativeExists(0xAF1B44ADE11A2AB3ull) || !nativeExists(0xBADBA0A62170658Bull)) return -6;
        VEHICLE::SET_VEHICLE_ALARM(v,FALSE);
        return observe_vehicle(v);
    case Refuel:
        if (!nativeExists(0x27AF2B2CB362AC7Bull)) return -6;
        vh::invoke<void>(0x27AF2B2CB362AC7Bull, v, 1.0f);
        break;
    case Nitro:
        if (!nativeExists(0xF8D9720AB9633C40ull) || !nativeExists(0xF8608BD96BB7A1E7ull)) return -6;
        vh::invoke<void>(0xF8D9720AB9633C40ull, v, 0x587B20F4u);
        vh::invoke<void>(0xF8608BD96BB7A1E7ull, v, 1.0f);
        if (nativeFailureCount()!=failuresBefore) return -6;
        nitroTarget=camera_targeted ? vehicle_target::selected : vehicle_target::Target{};
        break;
    case Nearest: {
        if (camera_targeted || !nativeExists(0x8F49AC9944BF22DDull) ||
            !nativeExists(0x355B131B1FAD3E4Eull) || !nativeExists(0x61E3F9C208A4F29Dull)) return -6;
        const auto nearby=VEHICLE::GET_CLOSEST_VEHICLE(ENTITY::GET_ENTITY_COORDS(p,FALSE),50.f,0,70);
        if (!nearby.valid()) return -5;
        const auto driver=VEHICLE::GET_PED_IN_VEHICLE_SEAT(nearby,-1);
        if (nativeFailureCount()!=failuresBefore) return -6;
        if (driver==p) return int(id)+1;
        if (driver.valid() || !VEHICLE::IS_VEHICLE_SEAT_FREE(nearby,-1)) return -14;
        if (nativeFailureCount()!=failuresBefore) return -6;
        PED::SET_PED_INTO_VEHICLE(p,nearby,-1);
        return observeLater(id,opt,p,nearby);
    }
    case RemoveTracker: return -6;
    case Kit: {constexpr const char* kits[]={"LOADOUT_CHEAT_BASIC_WEAPONS","LOADOUT_CHEAT_GUNSLINGER_WEAPONS","LOADOUT_CHEAT_HEAVY_WEAPONS","LOADOUT_CHEAT_STEALTH_WEAPONS"};
        WEAPON::_GIVE_WEAPON_COLLECTION_TO_PED(p,gameHash(kits[opt]),gameHash("loadout"));break;}
    case Stars: PLAYER::CLEAR_PLAYER_WANTED_LEVEL(p); if(opt) PLAYER::VI_RAISE_PLAYER_WANTED_LEVEL(p,opt);
        return observeLater(id,opt,p);
    case AllVitals: {
        if (!nativeExists(0x9B2B5774602469A3ull) || !nativeExists(0xC3357AF4A6E5DEC9ull) ||
            !nativeExists(0x8A0D044446E8FB87ull)) return -6;
        int restored=0, unverified=0;
        for (int i=0; i<6; ++i) {
            const auto before=nativeFailureCount();
            const float max=PED::VI_GET_PED_VITAL_MAX(p,i);
            if (nativeFailureCount()!=before) { ++unverified; continue; }
            if (!(max>0.f) || !std::isfinite(max)) continue;
            PED::VI_SET_PED_VITAL(p,max,i);
            const float actual=PED::VI_GET_PED_VITAL(p,i);
            if (nativeFailureCount()==before && std::isfinite(actual) && actual>=max*.99f) ++restored;
            else ++unverified;
        }
        if (!restored) return -7;
        return unverified ? partial_vitals : int(id)+1;
    }
    case Clock: {constexpr int hours[]={6,12,19,0}; CLOCK::SET_CLOCK_TIME(hours[opt],0,0,FALSE);break;}
    case ShiftClock: CLOCK::SET_CLOCK_TIME((CLOCK::GET_CLOCK_HOURS()+(opt?23:1))%24,CLOCK::GET_CLOCK_MINUTES(),0,FALSE);break;
    case FreezeClock: CLOCK::PAUSE_CLOCK(opt!=0,FALSE);break;
    case Slow: MISC::SET_TIME_SCALE(speeds[opt]);break;
    case Weather: {
        if(!opt){MISC::CLEAR_WEATHER_TYPE_PERSIST();break;}
        Hash selected=gameHash(weatherTypes[opt]);
        MISC::SET_WEATHER_TYPE(selected,TRUE,FALSE,TRUE,0.f,FALSE,FALSE);
        return observeLater(id,opt,p);
    }
    case Gravity: MISC::SET_GRAVITY_LEVEL(opt);break;
    case Traffic: case Peds: case Scatter: break;
    case Radio: AUDIO::SKIP_RADIO_FORWARD();break;
    case Camera: CAM::STOP_GAMEPLAY_CAM_SHAKING(TRUE);break;
    case Effects: GRAPHICS::CLEAR_TIMECYCLE_MODIFIER();break;
    case ExplosiveAmmo:
        if (opt && (!nativeExists(0x32F80E5ECB9E97D7ull) || !nativeExists(0x26A8372BB81C7A4Full) ||
                    !nativeExists(0xF47CF152597E83EEull) || !nativeExists(0x6C660BB25792A0F9ull) ||
                    !nativeExists(0x6256DACF8290A709ull))) return -6;
        break;
    case OneShotKill:
        if (opt && (!nativeExists(0x32F80E5ECB9E97D7ull) || !nativeExists(0x26A8372BB81C7A4Full) ||
                    !nativeExists(0xF47CF152597E83EEull) || !nativeExists(0xD225B15A307E896Eull) ||
                    !nativeExists(0x742054EA53D89812ull))) return -6;
        break;
    case Noclip:
        if (!opt) {
            releaseNoclip();
            break;
        }
        if (!nativeExists(0x294E68AB82610485ull) || !nativeExists(0xF6BAC47309907DF6ull) ||
            !nativeExists(0x6C660BB25792A0F9ull) || !nativeExists(0xF467A691A6ACDFDFull) ||
            !nativeExists(0xEB31C3C7A18DFDD6ull) || !nativeExists(0x53E25C7ADC65CCAEull)) return -6;
        break;
    default: return -6;
    }
    if(nativeFailureCount()!=failuresBefore)return -6;
    activeOptions[id]=opt;
    return int(id)+1;
}
void tick(Ped p) {
    vehicle_target::drain(GetTickCount64());
    if(releaseRun.exchange(false)){
        {
            std::lock_guard<std::mutex> lock(commandMutex);
            commandQueue.erase(std::remove_if(commandQueue.begin(), commandQueue.end(),
                [](const QueuedAction& q) { return q.encoded / 16 == Run; }), commandQueue.end());
        }
        activeOptions[Run]=0;
        releaseRunOverride();
    }
    if(runOwner.valid() && runOwner!=p)releaseRunOverride();
    if(pending.id!=Count){
        auto before=nativeFailureCount();
        int result=checkEffect(p);
        if(nativeFailureCount()!=before)result=-6;
        if(result!=deferred){
            if (pending.camera_targeted || pending.id==SelectVehicleTarget) vehicle_target::publish(p);
            const auto id=pending.id;
            pending={};
            completeAction(id,result);
        }
    }
    if (const auto queued=pending.id==Count ? takeAction() : QueuedAction{}; queued.encoded!=idle) {
        const auto id=Id(queued.encoded/16);
        const int option=queued.encoded%16;
        auto before=nativeFailureCount();
        int result;
        if(GetTickCount64()-queued.queuedAt>=maxQueueAgeMs) result=-9;
        else if(lastPed.valid() && p!=lastPed && queued.encoded!=Nitro*16) result=-1;
        else result=apply(id,option==toggle_at_execution ? !activeOptions[id].load() : option,p);
        if(nativeFailureCount()!=before && queued.encoded/16!=AllVitals){pending={};result=-6;}
        if(result!=deferred){
            if (vehicle_target::explicit_selection && p.valid() &&
                features[queued.encoded/16].page==extras::Vehicle)
                vehicle_target::publish(p);
            completeAction(id,result);
        }
    }
    static ULONGLONG last_target_refresh=0;
    const auto now=GetTickCount64();
    if (vehicle_target::explicit_selection && now-last_target_refresh>=750) {
        last_target_refresh=now;
        if (vehicle_target::view_requested.exchange(false,std::memory_order_relaxed))
            vehicle_target::publish(p);
    }
    if (nitroTarget.vehicle.valid() && nitroTarget.owner!=p) {
        activeOptions[Nitro]=0;
        nitroTarget={};
    }
    if(!p.valid()) {lastPed={}; lastJump=false;return;}
    if(activeOptions[Jump]) {
        bool jumping=PED::IS_PED_JUMPING(p);
        if(p==lastPed && jumping && !lastJump)push(p,8,16);
        lastJump=jumping;
    }
    lastPed=p;
    if(int rate=activeOptions[Run]){
        vehicle_access::set_run_multiplier(p,rates[rate]);
        PED::SET_PED_MOVE_RATE_OVERRIDE(p,rates[rate]);
        runOwner=p;
    }
    if(int scale=activeOptions[Slow])MISC::SET_TIME_SCALE(speeds[scale]);
    if(int density=activeOptions[Traffic]){
        VEHICLE::SET_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(densities[density]);
        VEHICLE::SET_RANDOM_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(densities[density]);
        VEHICLE::SET_PARKED_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(densities[density]);
    }
    if(int density=activeOptions[Peds]){
        PED::SET_PED_DENSITY_MULTIPLIER_THIS_FRAME(densities[density]);
        PED::SET_SCENARIO_PED_DENSITY_MULTIPLIER_THIS_FRAME(densities[density]);
    }
    if(activeOptions[Scatter])PLAYER::SET_ALL_RANDOM_PEDS_FLEE_THIS_FRAME(p);
    if(activeOptions[AutoRepair] && GetTickCount64()-lastRepair>=1000){
        lastRepair=GetTickCount64();
        const auto& target=vehicle_target::auto_repair;
        if (target.vehicle.valid()) {
            if (vehicle_target::within_reach(target,p)) repair(target.vehicle);
            else { activeOptions[AutoRepair]=0; vehicle_target::auto_repair={}; }
        } else {
            auto v=PED::GET_VEHICLE_PED_IS_USING(p,FALSE);
            if(v.valid())repair(v);
        }
    }
    static ULONGLONG lastNitro=0;
    if(activeOptions[Nitro] && GetTickCount64()-lastNitro>=500){
        lastNitro=GetTickCount64();
        ::Vehicle v{};
        if (nitroTarget.vehicle.valid()) {
            if (!vehicle_target::within_reach(nitroTarget,p)) {
                activeOptions[Nitro]=0;
                nitroTarget={};
                return;
            }
            v=nitroTarget.vehicle;
        } else {
            v=PED::GET_VEHICLE_PED_IS_USING(p,FALSE);
        }
        if(v.valid() && nativeExists(0xF8608BD96BB7A1E7ull))
            vh::invoke<void>(0xF8608BD96BB7A1E7ull, v, 1.0f);
    }
    if (shotProbe.handle > 0) {
        if ((!activeOptions[ExplosiveAmmo] && !activeOptions[OneShotKill]) || shotProbe.ped != p ||
            !nativeExists(0xAEF704E212175383ull)) {
            shotProbe = {};
        } else {
            BOOL hit = FALSE;
            alignas(16) Vector3 endPos{}, normal{};
            alignas(16) Entity hitEnt{};
            const auto before = nativeFailureCount();
            const auto state = SHAPETEST::GET_SHAPE_TEST_RESULT(shotProbe.handle,
                reinterpret_cast<Any>(&hit), reinterpret_cast<Any>(&endPos),
                reinterpret_cast<Any>(&normal), reinterpret_cast<Any>(&hitEnt), FALSE);
            if (nativeFailureCount() != before) {
                shotProbe = {};
            } else if (state == 2) {
                shotProbe = {};
                if (hit && finitePosition(endPos)) {
                    if (activeOptions[OneShotKill] && hitEnt.valid() && hitEnt != p &&
                        ENTITY::DOES_ENTITY_EXIST(hitEnt) && ENTITY::IS_ENTITY_A_PED(hitEnt)) {
                        ENTITY::SET_ENTITY_HEALTH(hitEnt, 0, p, FALSE, FALSE);
                    }
                    if (activeOptions[ExplosiveAmmo] && nativeExists(0x6256DACF8290A709ull)) {
                        FIRE::ADD_EXPLOSION(endPos, 2, 1.0f, TRUE, FALSE, 0.5f);
                    }
                }
            } else if (++shotProbe.frames >= 8) {
                shotProbe = {};
            }
        }
    }
    if (shotProbe.handle == 0 && (activeOptions[ExplosiveAmmo] || activeOptions[OneShotKill]) &&
        nativeExists(0x32F80E5ECB9E97D7ull) && PED::IS_PED_SHOOTING(p) &&
        GetTickCount64() - lastShotProbeAt >= 80) {
        lastShotProbeAt = GetTickCount64();
        const int player = PLAYER::GET_PLAYER_INDEX();
        alignas(16) Entity target{};
        const bool aimed = nativeExists(0xF47CF152597E83EEull) &&
            PLAYER::GET_ENTITY_PLAYER_IS_FREE_AIMING_AT(player, reinterpret_cast<Any>(&target)) &&
            target.valid() && ENTITY::DOES_ENTITY_EXIST(target) && target != p;
        if (aimed) {
            if (activeOptions[OneShotKill] && ENTITY::IS_ENTITY_A_PED(target)) {
                ENTITY::SET_ENTITY_HEALTH(target, 0, p, FALSE, FALSE);
            }
            if (activeOptions[ExplosiveAmmo] && nativeExists(0x6256DACF8290A709ull)) {
                const Vector3 pos = ENTITY::GET_ENTITY_COORDS(target, TRUE);
                if (finitePosition(pos)) FIRE::ADD_EXPLOSION(pos, 2, 1.0f, TRUE, FALSE, 0.5f);
            }
        } else if (nativeExists(0xF467A691A6ACDFDFull) && nativeExists(0xA7D6A859FDAD2D4Aull) &&
                   nativeExists(0xC22B06F181160A27ull) && nativeExists(0xAEF704E212175383ull)) {
            const auto before = nativeFailureCount();
            const Vector3 cam = CAM::GET_GAMEPLAY_CAM_COORD();
            const Vector3 rot = CAM::GET_GAMEPLAY_CAM_ROT(2);
            const Vector3 pedPos = ENTITY::GET_ENTITY_COORDS(p, TRUE);
            if (nativeFailureCount() == before && finitePosition(cam) && finitePosition(pedPos) &&
                std::isfinite(rot.x) && std::isfinite(rot.z)) {
                // Scarlett gameplay camera rotation is already in radians.
                const float rx = rot.x;
                const float rz = rot.z;
                const float cx = std::cos(rx);
                const Vector3 dir{-std::sin(rz) * cx, std::cos(rz) * cx, std::sin(rx), 0.f};
                const float pedProj = (pedPos.x - cam.x) * dir.x + (pedPos.y - cam.y) * dir.y +
                    (pedPos.z - cam.z) * dir.z;
                const float startDist = std::clamp(pedProj, 1.0f, 12.0f);
                const Vector3 from{cam.x + dir.x * startDist, cam.y + dir.y * startDist, cam.z + dir.z * startDist, 0.f};
                const Vector3 to{cam.x + dir.x * 250.f, cam.y + dir.y * 250.f, cam.z + dir.z * 250.f, 0.f};
                const int probe = SHAPETEST::START_SHAPE_TEST_LOS_PROBE(from, to, -1, p, 0);
                if (nativeFailureCount() == before && probe > 0) {
                    shotProbe = {probe, 0, p};
                }
            }
        }
    }
    if (activeOptions[Noclip]) {
        Entity mover = PED::GET_VEHICLE_PED_IS_USING(p, FALSE);
        if (!mover.valid() || !ENTITY::DOES_ENTITY_EXIST(mover)) mover = p;
        if (noclipEntity != mover) {
            if (noclipEntity.valid()) releaseNoclip();
            noclipEntity = mover;
            ENTITY::FREEZE_ENTITY_POSITION(mover, TRUE);
            ENTITY::SET_ENTITY_COLLISION(mover, FALSE, FALSE, FALSE);
        }
        const ULONGLONG tick_now = GetTickCount64();
        const float dt = noclipLastTick
            ? std::clamp(static_cast<float>(tick_now - noclipLastTick) * 0.001f, 0.001f, 0.2f)
            : std::clamp(MISC::GET_FRAME_TIME(), 0.001f, 0.2f);
        noclipLastTick = tick_now;
        const Vector3 pos = ENTITY::GET_ENTITY_COORDS(mover, FALSE);
        const Vector3 cam = CAM::GET_GAMEPLAY_CAM_COORD();
        const float dx = pos.x - cam.x, dy = pos.y - cam.y, dz = pos.z - cam.z;
        const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (len > 0.01f && len < 10000.f) {
            const float speed = ((GetAsyncKeyState(VK_SHIFT) & 0x8000) ? 75.0f : 20.0f) * dt;
            const float fwd_input = ((GetAsyncKeyState('W') & 0x8000) ? 1.0f : 0.0f) -
                ((GetAsyncKeyState('S') & 0x8000) ? 1.0f : 0.0f);
            const float strafe_input = ((GetAsyncKeyState('D') & 0x8000) ? 1.0f : 0.0f) -
                ((GetAsyncKeyState('A') & 0x8000) ? 1.0f : 0.0f);
            const float up_input = ((GetAsyncKeyState(VK_SPACE) & 0x8000) ? 1.0f : 0.0f) -
                ((GetAsyncKeyState(VK_CONTROL) & 0x8000) ? 1.0f : 0.0f);
            if (fwd_input != 0.0f || strafe_input != 0.0f || up_input != 0.0f) {
                const float fx = dx / len, fy = dy / len, fz = dz / len;
                const float hlen = std::hypot(fx, fy);
                const float rx = hlen > 0.001f ? fy / hlen : 0.0f;
                const float ry = hlen > 0.001f ? -fx / hlen : 0.0f;
                const Vector3 to{
                    pos.x + (fx * fwd_input + rx * strafe_input) * speed,
                    pos.y + (fy * fwd_input + ry * strafe_input) * speed,
                    pos.z + fz * fwd_input * speed + up_input * speed,
                    0.f
                };
                ENTITY::SET_ENTITY_COORDS_NO_OFFSET(mover, to, FALSE, FALSE, FALSE, -1.f);
            }
        }
    } else if (noclipEntity.valid()) {
        releaseNoclip();
    }
}
}
extern "C" __declspec(dllexport) int extraControl(int operation,int id,int option) {
    using namespace extension;
    if(operation==2)return nextResult(false);
    if(operation==tagged_results)return option==1 ? 1 : nextResult(true);
    if(operation==3)return vehicle_target::view(id);
    if(operation==4){ spamProtection.store(id!=0,std::memory_order_relaxed); return 1; }
    if(id<0 || id>=Count)return 0;
    if(operation==1)return activeOptions[id];
    if(operation!=0 && operation!=submit_action)return 0;
    const bool toggle=operation==submit_action && option==toggle_at_execution && features[id].toggle;
    if ((!ready.load() && !(id==Nitro && (!option || (toggle && activeOptions[id].load())))) ||
        (!toggle && (option<0 || option>=(std::max)(1,features[id].count))))return 0;
    const int result=enqueueAction(id*16+option);
    return operation==0 ? result==1 : result;
}
