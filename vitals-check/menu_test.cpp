#include <windows.h>
#include "../sdk-input/src/game/teleport_write.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <vector>
#include <string>
#include <limits>
#include <set>
#include <source_location>
static std::vector<victory_menu_item> rows;
static std::set<std::string> binding_ids;
static const int* settings_page=nullptr;
static victory_menu_api menu{};
static victory_game_api game{};
static victory_wanted_status wanted{};
static victory_wanted_mode mode=VICTORY_WANTED_HIDE_IDENTITY;
static std::string message;
static victory_menu_tone tone;
static victory_game_result wantedResult=VICTORY_GAME_OK;
static uint32_t catalogType = 42;
static const char* catalogName="Shotgun";
static uint32_t hour=23, minute=45;
static victory_vec3 position{1,2,3};
static void require(bool ok,const std::source_location at=std::source_location::current()){
    if(!ok){std::fprintf(stderr,"menu check failed at line %u\n",at.line());std::exit(1);}
}
static auto& find(const char* label){
    for(auto& r:rows)if(!std::strcmp(r.label,label))return r;
    std::exit(2);
}
static void activate(const char* label){auto& r=find(label); r.on_activate(r.user);}
static void check_teleport_writes() {
    static std::array<int,3> positions{};
    static int fail_write, unreadable;
    static bool fail_restore, copy_before_failure;
    const auto read=[](uintptr_t i,void* dst,size_t size) {
        if (int(i)==unreadable) return false;
        std::memcpy(dst,&positions[i],size);
        return true;
    };
    const auto write=[](uintptr_t i,const void* src,size_t size) {
        const auto value=*static_cast<const int*>(src);
        if (int(i)==fail_write && value==40) {
            if (copy_before_failure) positions[i]=value;
            return false;
        }
        if (int(i)==fail_write && fail_restore) return false;
        std::memcpy(&positions[i],src,size);
        return true;
    };
    const int target=40;
    const std::array<teleport::teleport_write,3> steps={{{0,&target,sizeof(target)},
        {1,&target,sizeof(target)}, {2,&target,sizeof(target)}}};
    const std::array initial{1,2,3};
    positions=initial;
    fail_write=1;
    unreadable=-1;
    copy_before_failure=true;
    require(teleport::write_teleport_positions(steps,read,write)==VICTORY_GAME_FAILED && positions==initial);
    fail_restore=true;
    require(teleport::write_teleport_positions(steps,read,write)==VICTORY_GAME_PARTIAL &&
        positions==std::array{1,40,3});
    positions=initial;
    copy_before_failure=false;
    require(teleport::write_teleport_positions(steps,read,write)==VICTORY_GAME_FAILED && positions==initial);
    fail_write=-1;
    unreadable=2;
    require(teleport::write_teleport_positions(steps,read,write)==VICTORY_GAME_FAILED && positions==initial);
    unreadable=-1;
    require(teleport::write_teleport_positions(steps,read,write)==VICTORY_GAME_OK &&
        positions==std::array{40,40,40});
}
int wmain(int argc,wchar_t** argv){
    check_teleport_writes();
    require(argc==2);
    auto dll=LoadLibraryW(argv[1]);require(dll!=nullptr);
    auto query=reinterpret_cast<victory_mod_query_fn>(GetProcAddress(dll,"victory_mod_query"));require(query!=nullptr);
    require(std::strcmp(query()->name,"GTA 6 Vice Trainer")==0);
    victory_mod_host_api host{};host.struct_size=sizeof(host);
    host.game=[]()->const victory_game_api*{return &game;};
    host.menu=[]()->const victory_menu_api*{return &menu;};
    host.log=[](victory_mod_log_level,const char*){};
    menu.add_info=[](void(*)(void*,char*,size_t),void*){return 1;};
    menu.add_item=[](const victory_menu_item* r){
        rows.push_back(*r);
        if(r->binding_id) require(binding_ids.insert(r->binding_id).second);
        return 1;
    };
    menu.set_status=[](victory_menu_tone status,const char* msg){tone=status;message=msg;};
    menu.is_open=[](){return 0;};
    game.player_position=[](victory_vec3* v){*v=position;return VICTORY_GAME_OK;};
    game.teleport_player=[](const victory_vec3* v){position=*v;return VICTORY_GAME_OK;};
    game.world_time=[](uint32_t* h,uint32_t* m){*h=hour;if(m)*m=minute;return VICTORY_GAME_OK;};
    game.set_world_time=[](uint32_t h,uint32_t m){hour=h;minute=m;return VICTORY_GAME_OK;};
    game.wanted_mode=[](){return mode;};
    game.set_wanted_mode=[](victory_wanted_mode next){if(wantedResult==VICTORY_GAME_OK)mode=next;return wantedResult;};
    game.wanted_status=[](victory_wanted_status* out){*out=wanted;return VICTORY_GAME_OK;};
    game.available=[](victory_game_feature){return 1;};
    game.weapon_count=[](){return uint32_t{1};};
    game.weapon_info=[](uint32_t,victory_weapon_info* out){
        out->type=catalogType;strcpy_s(out->name,catalogName);return VICTORY_GAME_OK;
    };
    query()->on_load(&host);
    wantedResult=VICTORY_GAME_NOT_READY;
    activate("Aranma modu");
    require(mode==VICTORY_WANTED_HIDE_IDENTITY && tone==VICTORY_MENU_BAD);
    wantedResult=VICTORY_GAME_OK;
    auto& weapon=find("Silah ver");
    char value[128]{};
    for(auto pair: {std::pair{"Shotgun","Av tüfeği"}, {"Deever Tech DSG","Deever Tech DSG"},
                    {"Pipe","Boru"}, {"Model X (Pistol)","Model X (Tabanca)"}}){
        catalogName=pair.first;weapon.value(weapon.user,value,sizeof(value));
        require(std::string(value)=="<  "+std::string(pair.second)+"  (1/1)  >");
    }
    for (auto entry : {std::pair{0xDC972F17u,"Boru anahtarı (A)"},
                       {0x2ADA4BA0u,"Boru anahtarı (B)"}, {0x5DDF8E20u,"Güdümlü roketatar"}}) {
        catalogType = entry.first;
        catalogName = catalogType == 0x5DDF8E20u ? "Silah 5DDF8E20" : "Pipe Wrench";
        weapon.value(weapon.user,value,sizeof(value));
        require(std::string(value) == "<  "+std::string(entry.second)+"  (1/1)  >");
    }
    catalogType=0x63701876u;
    for (const char* placeholder : {"Silah 63701876","Unknown weapon",""}) {
        catalogName=placeholder;
        weapon.value(weapon.user,value,sizeof(value));
        require(std::string(value)=="<  Duke 1922  (1/1)  >");
    }
    for (auto [type,label] : {std::pair{0x3BB4EDF6u,"Çekiç (Hammer Lady)"},
        {0x57DF654Fu,"Kürek (Shovel 02A)"}, {0xCD41EFD4u,"Bel küreği (Spade 02A)"},
        {0x7834603Fu,"Fırlatılabilir eşya (varsayılan)"}, {0xA120AF7Bu,"Gelişmiş dürbün"}}) {
        catalogType=type;
        catalogName="Unknown weapon";
        weapon.value(weapon.user,value,sizeof(value));
        require(std::string(value)=="<  "+std::string(label)+"  (1/1)  >");
    }
    catalogType=0x12345678u;
    catalogName="Silah 12345678";
    weapon.value(weapon.user,value,sizeof(value));
    require(std::string(value)=="<  Adı bilinmeyen silah (12345678)  (1/1)  >");
    catalogName="Shotgun";
    auto& cat=find("Kategori");
    for(int count:{6,19,4,12}){
        cat.on_activate(cat.user);
        int shown=0;for(const auto& r:rows)if(r.visible && r.visible(r.user))++shown;
        require(shown==count);
    }
    cat.on_activate(cat.user);
    activate("Konumu kaydet");
    position={4,5,6};
    auto& save=find("Konumu kaydet");save.on_adjust(save.user,1,0,0);activate("Konumu kaydet");
    save.on_adjust(save.user,-1,0,0);activate("Kayıtlı konuma git");require(position.z==3);
    activate("Işınlanmayı geri al");require(position.z==6);
    activate("Skyfall");require(position.z==106);
    activate("Işınlanmayı geri al");require(position.z==6);
    activate("Yukarı ışınlan");require(position.z==31);
    position.x=std::numeric_limits<float>::quiet_NaN();
    activate("Konumu kaydet");
    position={4,5,6};
    activate("Kayıtlı konuma git");
    require(position.x==1 && position.z==3);
    activate("Saati ileri veya geri al");require(hour==0 && minute==45);
    activate("Günün vakti");require(hour==6 && minute==0);
    wanted.level=4;wanted.police_engaged=1;activate("Aranma seviyesini ayarla");require(mode==VICTORY_WANTED_NEVER);
    victory_mod_frame frame{};
    query()->on_frame(&frame);require(mode==VICTORY_WANTED_NEVER);
    wanted={};
    query()->on_frame(&frame);require(mode==VICTORY_WANTED_HIDE_IDENTITY && message=="Kovalamaca bitti: 0 yıldız");
    auto& stars=find("Aranma seviyesini ayarla");stars.on_adjust(stars.user,1,0,0);wanted.level=4;
    activate("Aranma seviyesini ayarla");require(mode==VICTORY_WANTED_NEVER);
    wanted={};query()->on_frame(&frame);
    require(mode==VICTORY_WANTED_HIDE_IDENTITY && message.find("1 yıldız istenemedi")!=std::string::npos);
    catalogType = 0x25EAE03C;
    catalogName = "Sticky Bomb";
    weapon.value(weapon.user, value, sizeof(value));
    require(std::string(value) == "<  Yapışkan bomba  (1/1)  >");
    game.give_weapon = [](uint32_t type, uint32_t rounds) {
        require(type == 0x25EAE03C && rounds == 500);
        return VICTORY_GAME_PENDING;
    };
    activate("Silah ver");
    require(message == "Yapışkan bomba veriliyor...");
    game.give_weapon_result=[](uint32_t*) { return VICTORY_GAME_OK; };
    game.weapon_equipped=[](uint32_t type) { require(type==0x25EAE03C); return 0; };
    query()->on_frame(&frame);
    frame.delta_seconds=2.6f;
    query()->on_frame(&frame);
    require(message=="Yapışkan bomba: verme isteği işlendi, kuşanma doğrulanamadı");
    activate("Silah ver");
    require(message=="Yapışkan bomba veriliyor...");
    game.struct_size=sizeof(game);
    static std::vector<std::string> item_queries;
    game.find_item=[](const char* name,uint32_t*) {
        item_queries.emplace_back(name);
        return VICTORY_GAME_INVALID_ARGUMENT;
    };
    game.item_count=[]() -> uint32_t { return 2947; };
    game.item_info=[](uint32_t index,victory_weapon_info* out) {
        out->type=index+1;
        strcpy_s(out->name,"Internal catalog entry");
        return VICTORY_GAME_OK;
    };
    auto& supply=find("Eşya ver");
    const auto expect_supply=[&](const char* expected) {
        supply.value(supply.user,value,sizeof(value));
        require(std::string(value)==expected);
    };
    expect_supply("< Sigara >");
    game.give_weapon_result=[](uint32_t*) { return VICTORY_GAME_PENDING; };
    const auto expect_lookup=[&](const char* row, const char* internal, const char* label) {
        item_queries.clear();
        activate(row);
        for (int i=0; i<5; ++i) query()->on_frame(&frame);
        require(!item_queries.empty() && item_queries.front()==internal);
        require(message==std::string(label)+" bu adla katalogda bulunamadı");
    };
    for (auto [label, internal] : {
        std::pair{"Adrenalin","consumable_pocket_bullshark_001"},
        std::pair{"Zombix","consumable_pocket_pills_001"},
        std::pair{"Bandaj","Bandage"},
        std::pair{"Macizo puro","consumable_pocket_cigars_001"},
        std::pair{"Driip vape","consumable_pocket_vape_001"},
        std::pair{"Pure Manifestick","consumable_pocket_manifestick_002"},
        std::pair{"Vitality Manifestick","consumable_pocket_manifestick_001"}
    }) {
        supply.on_adjust(supply.user,1,0,0);
        expect_supply((std::string("< ")+label+" >").c_str());
        expect_lookup("Eşya ver",internal,label);
    }
    supply.on_adjust(supply.user,1,0,0);
    expect_supply("< Sigara >");
    auto& equipment=find("Ekipman ver");
    for (auto [label, internal] : {
        std::pair{"Paraşüt","tool_parachute_backpack"},
        std::pair{"Polis tarayıcı","tool_police_scanner"},
        std::pair{"Key Cloner","tool_key_cloner"}
    }) {
        equipment.value(equipment.user,value,sizeof(value));
        require(std::string(value)==std::string("< ")+label+" >");
        expect_lookup("Ekipman ver",internal,label);
        equipment.on_adjust(equipment.user,1,0,0);
    }
    static int teleports=0;
    game.waypoint=[](victory_vec3* out){*out={100,200,10};return VICTORY_GAME_OK;};
    game.teleport_player=[](const victory_vec3*){++teleports;return VICTORY_GAME_OK;};
    activate("İşaretli noktaya ışınlan");
    require(teleports==1 && message=="Işınlanma gönderildi. Varış kontrol ediliyor");
    activate("İşaretli noktaya ışınlan");
    require(teleports==1);
    position={100,200,10};
    frame.delta_seconds=0.2f;
    query()->on_frame(&frame);
    require(message.find("İşaretli noktaya ulaştın")!=std::string::npos);
    frame.delta_seconds=5.f;
    query()->on_frame(&frame);
    activate("İşaretli noktaya ışınlan");
    require(teleports==1 && message=="Zaten harita işaretinin yakınındasın");
    static victory_game_result teleportResult=VICTORY_GAME_PARTIAL;
    game.teleport_player=[](const victory_vec3* v){position=*v;return teleportResult;};
    activate("Skyfall");
    require(position.z==110 && tone==VICTORY_MENU_BAD &&
        message=="Işınlanma yarıda kaldı. Geri dönüş konumu kaydedildi");
    teleportResult=VICTORY_GAME_OK;
    activate("Işınlanmayı geri al");
    require(position.x==100 && position.y==200 && position.z==10 && tone==VICTORY_MENU_GOOD);

    static int spawnCalls=0;
    static uint32_t requestedModel=0;
    static uint32_t finishedModel=0;
    game.vehicle_model_count=[](){return 2u;};
    game.vehicle_model_info=[](uint32_t i,victory_vehicle_model* out){
        out->model_id=i+101;
        return VICTORY_GAME_OK;
    };
    game.spawn_vehicle=[](uint32_t id){++spawnCalls;requestedModel=id;return VICTORY_GAME_PENDING;};
    game.spawn_vehicle_result=[](uint32_t* id){
        if (!finishedModel) return VICTORY_GAME_PENDING;
        *id=finishedModel;
        return VICTORY_GAME_OK;
    };
    activate("Araç çağır");
    auto& spawn=find("Araç çağır");
    spawn.on_adjust(spawn.user,1,0,0);
    activate("Araç çağır");
    require(spawnCalls==1 && requestedModel==101);
    finishedModel=102;
    query()->on_frame(&frame);
    require(tone==VICTORY_MENU_BAD && message=="Araç çağırma sonucu doğrulanamadı");
    activate("Araç çağır");
    require(spawnCalls==2 && requestedModel==102);
    query()->on_frame(&frame);
    require(tone==VICTORY_MENU_GOOD && message=="Araç önünde oluşturuldu");
    const auto idx_clear=[&](){ for(size_t i=0;i<rows.size();++i) if(std::string(rows[i].label)=="Araç hedefini bırak") return i; return size_t(9999); }();
    const auto idx_cat=[&](){ for(size_t i=0;i<rows.size();++i) if(std::string(rows[i].label)=="Araç sınıfı") return i; return size_t(9999); }();
    const auto idx_spawn=[&](){ for(size_t i=0;i<rows.size();++i) if(std::string(rows[i].label)=="Araç çağır") return i; return size_t(9999); }();
    const auto idx_enter=[&](){ for(size_t i=0;i<rows.size();++i) if(std::string(rows[i].label)=="Çağrılan araca bin") return i; return size_t(9999); }();
    const auto idx_repair=[&](){ for(size_t i=0;i<rows.size();++i) if(std::string(rows[i].label)=="Aracı onar") return i; return size_t(9999); }();
    require(idx_clear+1==idx_cat && idx_cat+1==idx_spawn && idx_spawn+1==idx_enter && idx_enter<idx_repair);

    static int focus=0;
    game.focus_lock_state=[](){return focus;};
    game.set_focus_lock=[](int enabled){focus=enabled;return 1;};
    auto& focus_row=find("Sınırsız odak");
    focus_row.value(focus_row.user,value,sizeof(value));
    require(std::string(value)=="KAPALI");
    activate("Sınırsız odak");
    focus_row.value(focus_row.user,value,sizeof(value));
    require(focus==1 && std::string(value)=="AÇIK");
    activate("Sınırsız odak");
    require(focus==0);
    activate("Odağı yenile");
    require(message=="Odak yenileme bu oturumda hazır değil");
    const auto row_count=rows.size();
    rows.clear();
    binding_ids.clear();
    menu.struct_size=sizeof(menu);
    menu.add_settings=[](const int* page,int settings){
        require(settings==5);
        settings_page=page;
    };
    menu.translate=[](const char* text)->const char*{
        if(!std::strcmp(text,"Odak yenileme bu oturumda hazır değil")) return "Focus restoration is unavailable in this session.";
        return text;
    };
    query()->on_load(&host);
    require(settings_page && *settings_page==0);
    require(find("Kategori").tab_count==6 && binding_ids.size()==row_count-1);
    find("Kategori").on_adjust(nullptr,-1,0,0);
    require(*settings_page==5);
    activate("Odağı yenile");
    require(message=="Focus restoration is unavailable in this session.");
    std::printf("Menu tests passed (%zu action shortcut IDs and six categories)\n",binding_ids.size());
}
