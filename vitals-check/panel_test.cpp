#include "menu.cpp"
#include <cstdlib>
namespace host {
static std::vector<std::string> trace_lines;
void enter_mod(void*){} void leave_mod(){} void fault_mod(void*) noexcept {} void log(victory_mod_log_level,const char*){}
void trace(std::string_view line) {trace_lines.emplace_back(line);}
}
static float w,h;
static bool selectedVisible=false;
static bool capture=false;
static std::vector<std::string> update_text;
static bool capture_updates=false;
static std::string drawn; static float panelWidth,panelHeight,panelLeft,panelTop;
void bounds(float x,float y,float width,float height){if(x<0||y<0||x+width>w+0.01||y+height>h+0.01) std::exit(3);}
void rect(float x,float y,float width,float height,uint32_t color){if(color==0x101E2AFF){panelWidth=width;panelHeight=height;panelLeft=x;panelTop=y;}bounds(x,y,width,height);}
void measure(float size,const char* s,float* width,float* height){if(width)*width=size*0.55f*strlen(s);if(height)*height=size;}
void text(float x,float y,float size,uint32_t color,const char* s){if(capture_updates)update_text.emplace_back(s);if(capture && color==0x78D5CCFF && size!=15){if(!drawn.empty())drawn+=" ";drawn+=s;}float width;measure(size,s,&width,nullptr);bounds(x,y,width,size);if(s==menu::items[menu::selected].label)selectedVisible=true;}
static int activeTab=0, activations=0, change=0;
static int pressedKey=0, heldKey=0;
static void interactions() {
    menu::items.clear();
    menu::set_current(reinterpret_cast<void*>(1),"Menu");
    static const char* names[]={"Ana menü","Hareket","Araç","Oyuncu","Dünya"};
    victory_menu_item tabs{}; tabs.struct_size=sizeof(tabs); tabs.label="Kategori";
    tabs.tab_names=names; tabs.tab_count=5; tabs.active_tab=&activeTab;
    tabs.on_adjust=[](void*,int dir,int,int){activeTab=(activeTab+dir+5)%5;};
    menu::api()->add_item(&tabs);
    victory_menu_item item{}; item.struct_size=sizeof(item); item.label="Option";
    item.on_activate=[](void*){++activations;};
    item.on_adjust=[](void*,int dir,int,int){change+=dir;};
    item.value=[](void*,char* out,size_t size){std::snprintf(out,size,"Value %d",change);};
    for(int i=0;i<20;++i)menu::api()->add_item(&item);
    victory_mod_frame f{}; f.width=1280;f.height=720; w=1280;h=720;
    f.draw_rect=rect; f.draw_text=text; f.measure_text=measure; f.delta_seconds=.1f;
    f.key_pressed=[](uint32_t k){return int(k==pressedKey);};
    f.key_down=[](uint32_t k){return int(k==heldKey);};
    menu::open=true;menu::selected=0;capture=false;
    auto tick=[&]{menu::frame(&f);pressedKey=0;menu::pointer_input(-1,-1,false,0);};
    auto hit=[&](menu::Hit::Kind kind,int arg,int item, int wheel=0) {
        for(const auto& t:menu::targets)if(t.kind==kind && t.argument==arg && int(t.item)==item) {
            menu::pointer_input(t.x+2,t.y+2,true,wheel);return;
        }
        std::exit(9);
    };
    tick();hit(menu::Hit::Tab,4,0);tick();if(activeTab!=4)std::exit(10);
    pressedKey=VK_RIGHT;tick();if(activeTab!=0)std::exit(11);
    hit(menu::Hit::Activate,0,1,-1);tick();if(activations!=1 || menu::selected!=1)std::exit(12);
    hit(menu::Hit::Adjust,1,1);tick();if(change!=1 || activations!=1)std::exit(13);
    if (std::ranges::none_of(host::trace_lines,[](const auto& line){
        return line.find("event=adjust")!=line.npos && line.find("direction=right")!=line.npos &&
            line.find("input=mouse")!=line.npos && line.find("Option")!=line.npos;
    })) std::exit(49);
    if (host::trace_lines.back().find("event=selection")==std::string::npos ||
        host::trace_lines.back().find("value=Value 1")==std::string::npos) std::exit(50);
    hit(menu::Hit::Adjust,-1,1);tick();if(change!=0)std::exit(14);
    pressedKey=heldKey=VK_DOWN;for(int i=0;i<9;++i)tick();
    if(menu::selected<4)std::exit(15);
    size_t last=menu::selected;
    pressedKey=heldKey=VK_UP;for(int i=0;i<6;++i)tick();
    if(menu::selected>=last-1)std::exit(16);
    heldKey=0; tick();
    const size_t first_before=menu::list_first;
    float wheel_x=0, wheel_y=0;
    for(const auto& t:menu::targets)if(t.kind==menu::Hit::Activate){
        wheel_x=t.x+2; wheel_y=t.y+2;
        menu::pointer_input(wheel_x,wheel_y,false,-1);break;
    }
    tick();
    if(menu::list_first!=first_before+1)std::exit(17);
    menu::pointer_input(wheel_x,wheel_y,false,0);
    tick();
    if(menu::selected!=menu::list_first)std::exit(17);
    pressedKey='Q';tick();if(activeTab!=4 || menu::selected!=0)std::exit(19);
    menu::selected=2; pressedKey='E';tick();if(activeTab!=0 || menu::selected!=0)std::exit(20);
    hit(menu::Hit::Close,0,0);tick();if(menu::open)std::exit(18);
    pressedKey='E';tick();if(activeTab!=0)std::exit(21);
    pressedKey=VK_F5;tick();
    const float initialX=panelLeft, initialY=panelTop;
    const float draggedY=std::min(initialY+30.f,std::floor(h-panelHeight));
    menu::pointer_input(initialX+35,initialY+15,true,0,true);tick();
    menu::pointer_input(initialX+95,initialY+45,false,0,true);tick();
    if(panelLeft!=initialX+60 || panelTop!=draggedY || activations!=1)std::exit(22);
    menu::pointer_input(initialX+95,initialY+45,false,0,false);tick();
    pressedKey=VK_F5;tick();
    pressedKey=VK_F5;tick();
    if(panelLeft!=initialX+60 || panelTop!=draggedY)std::exit(23);
    menu::pointer_input(panelLeft+35,panelTop+15,true,0,true);tick();
    menu::pointer_input(0,0,false,0,true);tick();
    if(panelLeft!=0 || panelTop!=0)std::exit(24);
    menu::pointer_input(-1,-1,false,0,false);tick();
    menu::pointer_input(200,200,false,0,true);tick();
    if(panelLeft!=0 || panelTop!=0)std::exit(25);
    for(const auto& target:menu::targets) if(target.kind==menu::Hit::Activate) {
        menu::pointer_input(target.x+2,target.y+2,true,0,false,true);
        break;
    }
    tick();if(!menu::open || activations!=1)std::exit(48);
    menu::pointer_input(-8,20,true,0,false,true);tick();
    if(menu::open)std::exit(46);
    pressedKey=VK_F5;tick();
    menu::capture_binding="menu.toggle";
    hit(menu::Hit::Close,0,0);tick();
    if(menu::open || !menu::capture_binding.empty())std::exit(47);
}
static void preferences_interactions() {
    auto fixture=std::filesystem::temp_directory_path()/(L"vice-trainer-panel-"+std::to_wstring(GetCurrentProcessId()));
    wchar_t previous[32768];
    const auto length=GetEnvironmentVariableW(L"LOCALAPPDATA",previous,static_cast<DWORD>(std::size(previous)));
    SetEnvironmentVariableW(L"LOCALAPPDATA",fixture.c_str());

    menu::items.clear();
    menu::selected=0;
    menu::open=true;
    auto* owner=reinterpret_cast<void*>(2);
    menu::set_current(owner,"Trainer");
    victory_menu_item action{};
    action.struct_size=sizeof(action);
    action.label="Canı doldur";
    action.binding_id="action.heal";
    action.on_activate=[](void*){++activations;};
    action.visible=[](void*){return 0;};
    menu::api()->add_item(&action);
    int page=1;
    menu::api()->add_settings(&page,1);
    if(menu::items.size()!=17) std::exit(26);
    victory_mod_frame f{};
    f.width=1280;f.height=720;w=1280;h=720;
    f.draw_rect=rect; f.draw_text=text; f.measure_text=measure; f.delta_seconds=.1f;
    f.key_pressed=[](uint32_t k){return int(k==pressedKey);};
    f.key_down=[](uint32_t k){return int(k==heldKey);};
    const auto tick=[&](int key=0){pressedKey=key;menu::frame(&f);pressedKey=0;};
    menu::pointer_input(-1,-1,false,0);
    tick();
    if(std::string(menu::api()->translate("Canı doldur"))!="Restore health") std::exit(27);
    tick(VK_RETURN);
    if(std::string(menu::api()->translate("Canı doldur"))!="Canı doldur") std::exit(27);
    tick(VK_RETURN);
    if(std::string(menu::api()->translate("Canı doldur"))!="Restore health") std::exit(27);
    menu::selected=1;
    tick(VK_RIGHT);
    if(menu::preferences.transparency!=10) std::exit(27);

    menu::selected=15; // Settings contains language, opacity, close_on_outside, version_display, spam_protection, reset, nine controls and one action.
    tick(VK_RETURN);
    tick();
    tick(VK_F5); // F5 is already assigned to opening the menu.
    if(!menu::open || menu::capture_binding.empty() || menu::preferences.key("action.heal")) std::exit(28);
    tick('K');
    if(menu::preferences.key("action.heal")!='K' || !menu::capture_binding.empty()) std::exit(29);
    tick(VK_F5);
    const int before=activations;
    tick('K');
    if(menu::open || activations!=before+1) std::exit(30);
    const auto saved=menu_preferences::load(menu_preferences::file());
    if(!saved.english || saved.transparency!=10 || saved.key("action.heal")!='K') std::exit(31);

    tick(VK_F5);
    menu::selected=6;
    tick(VK_RETURN);
    tick();
    tick('P');
    tick('P');
    if(menu::open || menu::preferences.key(menu_preferences::Toggle)!='P') std::exit(32);
    tick('P');
    menu::selected=15;
    tick(VK_RETURN);
    tick();
    tick(VK_BACK);
    if(menu::preferences.key("action.heal")) std::exit(33);
    tick(VK_RETURN);
    tick();
    tick(VK_XBUTTON1);
    if(menu::preferences.key("action.heal")!=VK_XBUTTON1 || menu::key_name(VK_XBUTTON1)!="Mouse 4") std::exit(33);
    tick(VK_RETURN);
    tick();
    tick(VK_ESCAPE);
    if(menu::preferences.key("action.heal")) std::exit(33);
    tick(VK_RETURN);
    tick();
    tick(VK_XBUTTON1);
    if(menu::preferences.key("action.heal")!=VK_XBUTTON1) std::exit(33);
    const auto saved_mouse=menu_preferences::load(menu_preferences::file());
    if(saved_mouse.key("action.heal")!=VK_XBUTTON1) std::exit(33);

    menu::open=false;
    menu::configure_updates("0.14.2",nullptr);
    if(update_feed::parse("installed|bad|0.14.2") || update_feed::parse("arbitrary|0.14.1|0.14.2")) std::exit(34);
    menu::show_update(*update_feed::parse("downloading|0.14.1|0.14.2\r"),true);
    menu::show_update(*update_feed::parse("downloaded|0.14.1|0.14.2"),true);
    menu::show_update(*update_feed::parse("installed|0.14.0|0.14.1"),false);
    if(!menu::installed_transition.empty()) std::exit(35);
    menu::show_update(*update_feed::parse("installed|0.14.1|0.14.2"),false);
    capture_updates=true;
    tick();
    capture_updates=false;
    const auto displayed=[](std::string_view fragment){
        return std::ranges::any_of(update_text,[fragment](const auto& line){return line.find(fragment)!=line.npos;});
    };
    if(!displayed("Downloading update") || !displayed("Update downloaded") ||
       !displayed("Update installed · v0.14.1 → v0.14.2") || !displayed("Trainer menu  |  Installed v0.14.2") ||
       displayed("Trainer menu  |  v0.14.1 → v0.14.2"))
        std::exit(36);
    menu::set_game_loaded(true);
    update_text.clear();
    capture_updates=true;
    tick();
    capture_updates=false;
    if(displayed("Trainer menu") || displayed("Installed v0.14.2")) std::exit(41);
    tick('P');
    menu::selected=3;
    tick(VK_RIGHT); // HideVersionAfterLoad
    tick('P');
    update_text.clear();
    capture_updates=true;
    tick();
    capture_updates=false;
    if(!displayed("Trainer menu") || displayed("Installed v0.14.2")) std::exit(45);
    tick('P');
    menu::selected=3;
    tick(VK_RIGHT); // Always
    tick('P');
    update_text.clear();
    capture_updates=true;
    tick();
    capture_updates=false;
    if(!displayed("Trainer menu  |  Installed v0.14.2")) std::exit(42);
    tick('P');
    menu::pointer_input(1270,710,true,0);
    tick();
    menu::pointer_input(-1,-1,false,0);
    if(menu::open) std::exit(43);
    tick('P');
    menu::selected=2;
    tick(VK_RETURN);
    menu::pointer_input(1270,710,true,0);
    tick();
    menu::pointer_input(-1,-1,false,0);
    if(!menu::open || menu::preferences.close_on_outside_click) std::exit(44);
    menu::selected=4;
    tick(VK_RETURN);
    if(menu::preferences.spam_protection || menu::api()->spam_protection_enabled()!=0) std::exit(46);
    menu::selected=15;
    tick(VK_RETURN);
    tick();
    heldKey=VK_CONTROL;
    tick('K');
    if(menu::preferences.key("action.heal")!=(menu_preferences::ModCtrl|'K') ||
       menu::key_name(menu::preferences.key("action.heal"))!="Ctrl + K") std::exit(47);
    heldKey=0;
    tick('P');
    const int before_combo=activations;
    tick('K'); // plain K should NOT trigger Ctrl + K
    if(activations!=before_combo) std::exit(48);
    heldKey=VK_CONTROL;
    tick('K');
    heldKey=0;
    if(activations!=before_combo+1) std::exit(49);
    update_text.clear();
    menu::notices.clear();
    menu::show_update(*update_feed::parse("available|0.14.2|0.14.3"),false);
    capture_updates=true;
    tick();
    capture_updates=false;
    if(!displayed("Update available · v0.14.3") || !displayed("Trainer menu  |  Installed v0.14.2") ||
       displayed("v0.14.1 → v0.14.2") || displayed("v0.14.2 → v0.14.3")) std::exit(37);
    menu::remove_owner(owner);
    const auto path=menu_preferences::file();
    std::filesystem::remove(path);
    std::filesystem::remove(path.parent_path());
    std::filesystem::remove(fixture);
    SetEnvironmentVariableW(L"LOCALAPPDATA",length ? previous : nullptr);
}
int main(){
for(int i=0;i<38;++i){menu::Item item{};item.label="Item "+std::to_string(i);item.owner_name="CHEAT MENU";menu::items.push_back(item);}
std::vector<menu::Row> rows(38);for(size_t i=0;i<rows.size();++i){rows[i].item=i;strcpy_s(rows[i].value,"ON");}
for(auto [width,height]:{std::pair{320,200},{640,360},{864,776},{1280,720},{1920,1080},{2560,1440}}){
w=width;h=height;victory_mod_frame f{};f.width=width;f.height=height;f.draw_rect=rect;f.draw_text=text;f.measure_text=measure;
for(int i=0;i<76;++i){menu::selected=i<38?i:75-i;selectedVisible=false;menu::draw_panel(&f,rows,{"Wallet","Position"},"Description");if(!selectedVisible)return 4;}}
rows.resize(1);menu::selected=0;
menu::items[0].label="Give selected weapon";
const char* value="< Deever Tech DSG with extended magazine (114/115) >";
strcpy_s(rows[0].value,value);capture=true;
for(auto [width,height]:{std::pair{320,200},{640,360},{864,776},{1280,720},{1920,1080},{2560,1440}}){
    w=width;h=height;victory_mod_frame f{};f.width=width;f.height=height;f.draw_rect=rect;f.draw_text=text;f.measure_text=measure;
    drawn.clear();menu::draw_panel(&f,rows,{},"");
    if(drawn!=value || (width>=864 && panelHeight<=panelWidth))return 5;
    if(width==864 && panelWidth!=520)return 6;
    if(width==1280 && (panelWidth<629 || panelWidth>631))return 7;
    if(width>=1920 && panelWidth!=780)return 8;
}
interactions();puts("Tabs, arrows, row actions, wheel, close, drag and reopen passed");
preferences_interactions();puts("Language, shortcut capture, duplicate prevention, remapping and persistence passed");
puts("Update notices and installed version transition passed");
puts("456 panel selections and six full-length selected values passed");}
