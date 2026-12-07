#include <bit>
#include <cstdio>
#include <cstdlib>

#include "../vice-reference/src/vitals.cpp"

#define CHECK(x) do { if (!(x)) { std::printf("Failed on line %d\n", __LINE__); std::exit(2); } } while (0)

namespace {
void* mainFiber;
void* vitalsFiber;
uint64_t unavailableNative;
uint64_t nativeId;
uint64_t args[32];
int argc;
int health=30;
float stamina=6.f;
Ped player{1,0};
Hash heldWeapon=42;
bool weaponQueryWorks=true;
int clockWrites;

void WINAPI startVitals(void*) { runVitals(); }
void tick() { SwitchToFiber(vitalsFiber); }
}

uint8_t* gameBase() { return nullptr; }
uint64_t nativeFailureCount() { return 0; }
VH_API void logLine(const char*) {}
VH_API void scriptWait(DWORD) { SwitchToFiber(mainFiber); }
VH_API BOOL nativeExists(uint64_t id) { return id!=unavailableNative; }
VH_API void nativeInit(uint64_t id) { nativeId=id; argc=0; }
VH_API void nativePush64(uint64_t arg) { args[argc++]=arg; }
VH_API uint64_t* nativeCall() {
    static uint64_t cells[16]{};
    cells[0]=0;
    cells[1]=0;
    switch (nativeId) {
    case 0x6471F11FF69D8A77ull: cells[0]=player.a; break;
    case 0x92E8F3C3EA28A89Full: cells[0]=120; break;
    case 0x158C3F087DC97878ull: cells[0]=health; break;
    case 0x742054EA53D89812ull: health=static_cast<int>(args[2]); break;
    case 0x49EC11AA34BD501Dull: cells[0]=std::bit_cast<uint32_t>(100.f); break;
    case 0x76C5574A88A5E358ull: cells[0]=std::bit_cast<uint32_t>(stamina); break;
    case 0x76405DE098A97F2Full: stamina=std::bit_cast<float>(static_cast<uint32_t>(args[2])); break;
    case 0x465FE2ABC5781BB4ull:
        // A failed query may still touch the out parameter.
        *reinterpret_cast<Hash*>(args[2])=heldWeapon;
        cells[0]=weaponQueryWorks;
        break;
    case 0x04D21127C5AD3A60ull: ++clockWrites; break;
    }
    return cells;
}

int main() {
    mainFiber=ConvertThreadToFiber(nullptr);
    CHECK(mainFiber);
    vitalsFiber=CreateFiber(0,startVitals,nullptr);
    CHECK(vitalsFiber);
    CHECK(!vitalsControl(1));
    tick();
    CHECK(vitalsControl(1));
    tick();
    CHECK(health==120 && stamina==6.f && vitalsControl(5)==1);
    health=50;
    CHECK(vitalsControl(2));
    tick();
    CHECK(stamina==100.f && health==50 && vitalsControl(5)==2);
    CHECK(vitalsControl(3));
    stamina=20.f;
    tick();
    CHECK(stamina==100.f && vitalsControl(4));
    CHECK(vitalsControl(3));
    stamina=20.f;
    tick();
    CHECK(stamina==20.f);

    CHECK(inventoryControl(3,heldWeapon)==1);
    weaponQueryWorks=false;
    tick();
    CHECK(inventoryControl(3,heldWeapon)==0);
    player={2,0};
    tick();
    CHECK(inventoryControl(3,heldWeapon)==0);

    CHECK(vitalsControl(2));
    player={};
    tick();
    CHECK(vitalsControl(5)==-1 && !vitalsControl(0));
    DeleteFiber(vitalsFiber);

    unavailableNative=0x158C3F087DC97878ull;
    player={1,0};
    vitalsFiber=CreateFiber(0,startVitals,nullptr);
    CHECK(vitalsFiber);
    tick();
    CHECK(vitalsControl(0) && !vitalsControl(1) && vitalsControl(2));
    CHECK(extraControl(0,extras::Clock,0)==1);
    tick();
    CHECK(extraControl(2,0,0)==extras::Clock+1 && clockWrites==1);
    DeleteFiber(vitalsFiber);
    CHECK(ConvertFiberToThread());
    std::puts("Vitals action, availability and weapon query checks passed");
}
