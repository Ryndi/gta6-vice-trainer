#define VICEHOOK_BUILDING
#include "../vice-reference/sdk/inc/natives.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
std::atomic<bool> ready{true};
uint64_t currentId, failures, badId;
bool entityAvailable=true;
uint64_t nativeFailureCount(){return failures;}

uint64_t args[32], xyz[2], weather, stars;
int n;
int wakes=0, boosts=0, restoredPlayer=0;
uint64_t maxStamina=0x42c80000,currentStamina=0x41000000;
bool awake=false;
Entity occupied{1,0};
Entity rayTarget{2,0}, alarmWrite{}, seatWrite{}, trackerWrite{};
Entity driver{1,0}, nitroWrite{};
bool ignoreSeatWrites=false;
int nitroFills=0, vitalWrites=0, failedVital=-1;
bool alarmActive=true;
int rayState=2;
bool missNextRay=false, currentRayMisses=false;

bool ignoreWrites=false;
uint64_t speedBits=0;
Vector3 vehicleVelocity{};
VH_API void nativeInit(uint64_t id){currentId=id;n=0;}
VH_API void nativePush64(uint64_t v){args[n++]=v;}
VH_API BOOL nativeExists(uint64_t id){return id!=badId;}
VH_API void logLine(const char*) {}
VH_API uint64_t* nativeCall(){
    static uint64_t cells[16]{};
    cells[0]=entityAvailable?1:0;cells[1]=0;
    if(currentId==badId)++failures;
    switch(currentId){
    case 0xE5D157829F6B52FEull: cells[0]=entityAvailable ? occupied.a : 0; break;
    case 0x13D4BE90ACAD1FDAull: case 0x7A22D9359FD97A42ull: cells[0]=0; break;
    case 0xC22B06F181160A27ull:
        currentRayMisses=missNextRay;
        missNextRay=false;
        cells[0]=7;
        break;
    case 0xAEF704E212175383ull:
        cells[0]=rayState;
        if (rayState==2) {
            const auto hit=currentRayMisses ? Entity{} : rayTarget;
            *reinterpret_cast<BOOL*>(args[1])=hit.valid();
            *reinterpret_cast<Entity*>(args[4])=hit;
        }
        break;
    case 0xAF1B44ADE11A2AB3ull:
        alarmWrite={args[0],args[1]};
        if (!ignoreWrites) alarmActive=args[2]!=0;
        break;
    case 0xBADBA0A62170658Bull: cells[0]=alarmActive; break;
    case 0x61E3F9C208A4F29Dull:
        seatWrite={args[2],args[3]};
        if (!ignoreWrites && !ignoreSeatWrites) {occupied=seatWrite;driver={args[0],args[1]};}
        break;
    case 0x8F49AC9944BF22DDull:
        cells[0]=Entity{args[0],args[1]}==occupied ? driver.a : 0;
        break;
    case 0x355B131B1FAD3E4Eull:
        cells[0]=entityAvailable && (Entity{args[0],args[1]}!=occupied || !driver.valid());
        break;
    case 0xF8608BD96BB7A1E7ull:
        nitroWrite={args[0],args[1]}; ++nitroFills;
        break;
    case 0xBAF45734DD937C4Eull: trackerWrite={args[0],args[1]}; break;
    case 0x81CC3E91BDEEC47Aull: case 0xBC4DDF7E6F240053ull: cells[0]=0x447a0000;break;
    case 0xAE9F3C41A9C67419ull: cells[0]=0x3f800000;break;
    case 0x0F1DF8CF8EFCEE52ull: awake=true;++wakes;break;
    case 0x60ED09180606D50Bull: if(args[2] && awake)++boosts;if(!ignoreWrites && (!args[2] || awake))speedBits=args[2];break;
    case 0x5AF5C62EF7A407F0ull: if(args[2]==0x3f800000)restoredPlayer=int(args[0]);break;
    case 0x49EC11AA34BD501Dull:cells[0]=maxStamina;break;
    case 0x76C5574A88A5E358ull:cells[0]=currentStamina;break;
    case 0x76405DE098A97F2Full:if(!ignoreWrites)currentStamina=maxStamina;break;
    case 0x5ACC207E04945AEFull: cells[0]=speedBits;break;
    case 0x95BE623A0D24F67Eull: std::memcpy(cells,&vehicleVelocity,sizeof(vehicleVelocity));break;
    case 0x91692E90E3664484ull: if (!ignoreWrites) std::memcpy(&vehicleVelocity,args+2,sizeof(vehicleVelocity));break;

    case 0xDA47D31E9BE29968ull: cells[0]=entityAvailable?3:0;break;
    case 0x6C660BB25792A0F9ull: std::memcpy(cells,xyz,sizeof(xyz));break;
    case 0x4F1ED7B7E7660CD7ull:{
        Vector3 v;std::memcpy(&v,xyz,sizeof(v));v.y+=5;std::memcpy(cells,&v,sizeof(v));break;
    }
    case 0xF9F5FD94F97BC258ull: case 0x53E25C7ADC65CCAEull:
        if(!ignoreWrites)std::memcpy(xyz,args+2,sizeof(xyz));break;
    case 0x6D738559B1B46693ull: if(!ignoreWrites)stars=0;break;
    case 0x88C97E5E37D82C5Full: if(!ignoreWrites)stars=args[2];break;
    case 0xF6740262543ACD06ull: cells[0]=stars;break;
    case 0x01F6A4A5A6E8B0E5ull: if(!ignoreWrites)weather=args[0];break;
    case 0x09D5557CAEFDE2C9ull: cells[0]=weather;break;
    case 0x9B2B5774602469A3ull: cells[0]=0x42c80000;break;
    case 0x8A0D044446E8FB87ull: cells[0]=int(args[2])==failedVital ? 0 : 0x42c80000;break;
    case 0xC3357AF4A6E5DEC9ull: ++vitalWrites;break;
    }
    return cells;
}
namespace vehicle_access {
constexpr int unavailable=-6, no_tracker=-10, fixed_tracker=-11;
struct LockState { uint32_t doors=2, engine=0x2000; };
Entity unlockWrite{};
Entity nearby{3,0};
uint32_t targetGeneration=0;
bool identity(Entity vehicle,uint32_t& handle) {
    if (!vehicle.valid()) return false;
    handle=static_cast<uint32_t>(vehicle.a)+targetGeneration;
    return true;
}
bool nearest(Vector3,Entity,Entity& target) {
    if (entityAvailable) target=nearby;
    return true;
}
bool read_lock(Entity vehicle,LockState& lock) {
    if (vehicle==unlockWrite && !ignoreWrites) lock={1,0};
    return true;
}
bool unlocked(const LockState& lock) {return lock.doors==1 && !(lock.engine&0x3000);}
bool unlock(Entity vehicle) {unlockWrite=vehicle; return true;}
bool set_run_multiplier(Entity,float) {return false;}
int read_tracker(Entity vehicle,uint32_t& part,uint32_t& handle) {
    if (!identity(vehicle,handle)) return unavailable;
    part=42;
    return trackerWrite==vehicle ? no_tracker : 1;
}
}
static ULONGLONG testMillis=10000;
#define GetTickCount64() testMillis
#include "../vice-reference/src/extras.inc"
#undef GetTickCount64
#include "../vice-reference/src/restore_stamina.inc"
int checks;
void check(bool condition,int id,int choice){
    ++checks;
    if(!condition){std::fprintf(stderr,"Failed at id %d choice %d\n",id,choice);std::exit(1);}
}
int main(){
    using namespace extras;
    Ped player{1,0};
    for(int id=0;id<Count;++id){
        int total=(std::max)(features[id].count,1);
        for(int opt=0;opt<total;++opt){
            if (id==SelectVehicleTarget || id==Nearest) continue;
            entityAvailable=id!=Launch;
            check(extraControl(0,id,opt)==1,id,opt);
            check(extraControl(0,id,opt)==0,id,opt);
            extension::tick(player);
            extension::tick(player);
            check(extraControl(2,0,0)==id+1,id,opt);
            check(extraControl(1,id,0)==opt,id,opt);
            check(extraControl(2,0,0)==0,id,opt);
        }
        check(!extraControl(0,id,total),id,total);
    }
    entityAvailable=false;
    check(extension::apply(Repair,0,player)==-2,Repair,0);
    check(extension::apply(Partner,0,player)==-4,Partner,0);
    check(extension::apply(Nearest,0,player)==-5,Nearest,0);
    check(extension::apply(Clock,0,{})==-1,Clock,0);
    entityAvailable=true;
    VEHICLE::SET_VEHICLE_FIXED(player);badId=currentId;
    check((extension::tick(player), extraControl(0,Repair,0) && (extension::tick(player),extraControl(2,0,0)==-6)),Repair,0);
    badId=0;
    check(extension::apply(Scatter,0,player)>0,Scatter,0);
    ignoreWrites=true;
    for (auto id:{Step,Stars,Weather}){
        check(extraControl(0,id,id==Step?0:1)==1,id,1);
        extension::tick(player);
        check(extraControl(2,0,0)==0,id,1);
        extension::pending.started-=1600;
        extension::tick(player);
        check(extraControl(2,0,0)==-7,id,1);
    }
    check(extraControl(0,Run,2)==1,Run,2);
    testMillis+=6000;
    check(extraControl(2,0,0)==-9,Run,2);
    extension::tick(player);
    check(extraControl(1,Run,0)!=2,Run,2);
    check(extraControl(0,Run,2)==1,Run,2);
    extension::tick(Ped{17,0});
    check(extraControl(2,0,0)==-1,Run,2);
    check(wakes>=2 && boosts>=1,Boost,1);
    check(restoredPlayer==1 && extension::runOwner.a==17,Run,2);
    extension::releaseRun=true;extension::tick(Ped{17,0});
    check(restoredPlayer==17 && extraControl(1,Run,0)==0,Run,0);
    check(!restoreStamina(player),AllVitals,1);
    ignoreWrites=false;check(restoreStamina(player),AllVitals,2);
    maxStamina=0xbf800000;check(!restoreStamina(player),AllVitals,3);
    auto run = [&](Id id,int option,int ticks) {
        check(extraControl(0,id,option)==1,id,option);
        while (ticks--) extension::tick(player);
        return extraControl(2,0,0);
    };
    const Entity chosen{2,0};
    extension::tick(player);
    occupied={1,0};
    rayTarget=chosen;
    alarmActive=true;
    vehicle_access::unlockWrite={};
    trackerWrite={};
    missNextRay=true;
    check(run(SelectVehicleTarget,0,3)==SelectVehicleTarget+1,SelectVehicleTarget,0);
    check(extraControl(3,0,0)==1,SelectVehicleTarget,0);
    check(run(DisableAlarm,0,2)==DisableAlarm+1 && alarmWrite==chosen && !alarmActive,DisableAlarm,0);
    alarmActive=true;
    ignoreWrites=true;
    check(run(DisableAlarm,0,2)==0,DisableAlarm,0);
    testMillis+=1500;
    extension::tick(player);
    check(extraControl(2,0,0)==-7 && alarmActive,DisableAlarm,0);
    ignoreWrites=false;
    check(run(Doors,3,2)==Doors+1 && vehicle_access::unlockWrite==chosen,Doors,3);
    check(run(RemoveTracker,0,2)==RemoveTracker+1 && trackerWrite==chosen,RemoveTracker,0);
    check(run(Nearest,0,3)==Nearest+1 && seatWrite==chosen,Nearest,0);
    driver={};
    ignoreSeatWrites=true;
    check(run(Nearest,0,3)==0,Nearest,1);
    testMillis+=1600;
    extension::tick(player);
    check(extraControl(2,0,0)==-7,Nearest,1);
    ignoreSeatWrites=false;
    check(run(Nearest,0,3)==Nearest+1 && driver==player,Nearest,1);
    occupied={1,0};
    check(run(Nitro,1,1)==Nitro+1 && nitroWrite==chosen,Nitro,1);
    const int fills=nitroFills;
    testMillis+=600;
    extension::tick(player);
    check(nitroFills==fills+1 && nitroWrite==chosen,Nitro,2);
    ++vehicle_access::targetGeneration;
    check(run(Nitro,0,1)==Nitro+1 && extraControl(1,Nitro,0)==0,Nitro,0);
    --vehicle_access::targetGeneration;
    check(run(Nitro,1,1)==Nitro+1,Nitro,3);
    const int beforeLoss=nitroFills;
    ++vehicle_access::targetGeneration;
    testMillis+=600;
    extension::tick(player);
    check(extraControl(1,Nitro,0)==0 && nitroFills==beforeLoss,Nitro,3);
    --vehicle_access::targetGeneration;
    failedVital=1;
    vitalWrites=0;
    check(run(AllVitals,0,1)==partial_vitals && vitalWrites==6,AllVitals,4);
    failedVital=-1;
    occupied={1,0};
    seatWrite={};
    check(run(Nearest,0,1)==0,Nearest,0);
    ++vehicle_access::targetGeneration;
    extension::tick(player);
    check(extraControl(2,0,0)==vehicle_target::stale && !seatWrite.valid(),Nearest,0);
    occupied={};
    alarmWrite={};
    check(run(DisableAlarm,0,1)==vehicle_target::stale && !alarmWrite.valid(),DisableAlarm,0);
    occupied={1,0};
    rayTarget={};
    check(run(SelectVehicleTarget,0,1+vehicle_target::sample_count)==vehicle_target::no_hit,SelectVehicleTarget,0);
    check(run(DisableAlarm,0,2)==DisableAlarm+1 && alarmWrite==occupied,DisableAlarm,0);
    occupied={};
    check(run(ClearVehicleTarget,0,1)==ClearVehicleTarget+1,ClearVehicleTarget,0);
    check(run(Nearest,0,3)==Nearest+1 && seatWrite==vehicle_access::nearby,Nearest,0);
    vehicleVelocity={3,4,20,0};
    check(extraControl(4,0,0)==1 && extraControl(submit_action,CarJump,0)==1 &&
        extraControl(submit_action,CarJump,0)==1 && extraControl(submit_action,Clock,0)==1,CarJump,0);
    extension::tick(player);
    check(vehicleVelocity.x==3 && vehicleVelocity.y==4 && vehicleVelocity.z==34,CarJump,0);
    check(extraControl(tagged_results,0,0)==0,CarJump,1);
    extension::tick(player);
    check(vehicleVelocity.z==48,CarJump,1);
    extension::tick(player);
    const auto jump_result=(CarJump+1)*256+128+CarJump+1;
    check(extraControl(tagged_results,0,0)==jump_result,CarJump,2);
    check(extraControl(tagged_results,0,0)==jump_result,CarJump,3);
    check(extraControl(tagged_results,0,0)==(Clock+1)*256+128+Clock+1,Clock,0);
    check(extraControl(submit_action,CarJump,0)==1,CarJump,4);
    extension::tick(player);
    check(extraControl(2,0,0)==jump_speed_limit,CarJump,4);
    vehicleVelocity={3,4,0,0};
    ignoreWrites=true;
    check(extraControl(submit_action,CarJump,0)==1,CarJump,5);
    extension::tick(player);
    testMillis+=350;
    extension::tick(player);
    check(extraControl(2,0,0)==-7,CarJump,5);
    ignoreWrites=false;
    check(extraControl(4,1,0)==1 && extraControl(submit_action,Scatter,toggle_at_execution)==1 &&
        extraControl(submit_action,Scatter,toggle_at_execution)==duplicate_request,Scatter,1);
    check(extraControl(4,0,0)==1 && extraControl(submit_action,Scatter,toggle_at_execution)==1,Scatter,2);
    const int scatter_before=extraControl(1,Scatter,0);
    extension::tick(player);
    check(extraControl(1,Scatter,0)==!scatter_before && extraControl(2,0,0)==Scatter+1,Scatter,3);
    extension::tick(player);
    check(extraControl(1,Scatter,0)==scatter_before && extraControl(2,0,0)==Scatter+1,Scatter,4);
    for (size_t i=0; i<extension::maxQueueSize; ++i)
        check(extraControl(submit_action,Clock,0)==1,Clock,1);
    check(extraControl(submit_action,Clock,0)==queue_full,Clock,2);
    testMillis+=6000;
    for (size_t i=0; i<extension::maxQueueSize; ++i)
        check(extraControl(tagged_results,0,0)==(Clock+1)*256+128-9,Clock,3);
    check(extraControl(tagged_results,0,0)==0,Clock,4);
    ready=false;check(!extraControl(0,Clock,0),Clock,0);
    std::printf("%d action and state checks passed\n",checks);
}
