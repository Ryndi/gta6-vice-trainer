// The SDK's in-game menu. Mods add rows (victory_menu_api); the panel, the keys and the status
// line live here. Everything runs on the thread that renders the frame, with the mods' callbacks.
#include "host.h"

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <list>
#include <string>
#include <vector>
#include "menu_preferences.h"

namespace menu {
namespace {

struct Item {
    void* owner = nullptr;
    std::string owner_name; // upper case, the panel's title while one mod owns every row
    std::string label;
    std::string description;
    std::string binding_id;
    victory_menu_item callbacks{};
};

struct Info {
    void* owner = nullptr;
    void(VICTORY_MOD_CALL* text)(void* user, char* out, size_t size) = nullptr;
    void* user = nullptr;
};

struct Notice {
    victory_menu_tone tone = VICTORY_MENU_INFO;
    std::string text;
    float left = 0.0f;
};

std::vector<Item> items;
std::vector<Info> infos;
std::vector<Notice> notices;
uint32_t generation = 0; // bumped whenever items or infos change

void* current_owner = nullptr;
std::string current_name;
bool several_owners = false;

bool open = false;
size_t selected = 0;
size_t list_first = 0;
int pending_scroll = 0;
bool sync_hover_after_scroll = false;
float panel_width_floor = 0.0f; // the panel only grows while it is open

std::string status = "Hazır";
victory_menu_tone status_tone = VICTORY_MENU_INFO;
float status_age = 1.0f;

struct Repeat { float timer{}; int direction{}; };
Repeat horizontal, vertical;
struct Hit {
    float x, y, w, h;
    size_t item;
    enum Kind { Activate, Adjust, Tab, Close, Drag } kind;
    int argument;
    bool contains(float px, float py) const {
        return px >= x && py >= y && px < x+w && py < y+h;
    }
};
std::vector<Hit> targets;
uint32_t hit_generation{}, hit_width{}, hit_height{};
float pointer_x=-1, pointer_y=-1;
float last_pointer_x=-1, last_pointer_y=-1;
bool pointer_click=false, pointer_down=false, pointer_close_only=false;
int wheel_steps=0;
struct PanelPosition {
    float x=0, y=0;
    float grab_x=0, grab_y=0;
    bool placed=false, dragging=false;
} panel_position;
struct PanelBounds {
    float x=0, y=0, w=0, h=0;
    bool contains(float px, float py) const {
        return px >= x && py >= y && px < x+w && py < y+h;
    }
} panel_bounds;
bool game_loaded=false;

using namespace menu_preferences;
Preferences preferences;
bool preferences_loaded=false;
std::string capture_binding;
bool capture_armed=false;
std::string installed_version;
std::string installed_transition;
bool update_pending=false;
void (*request_update)()=nullptr;

struct Translation { std::string_view turkish; const char* english; };
constexpr Translation translations[] = {
#include "trainer_english.inc"
};
const char* VICTORY_MOD_CALL translate(const char* text) {
    if(!text || !preferences.english) return text;
    const auto it=std::ranges::find(translations,std::string_view(text),&Translation::turkish);
    return it==std::end(translations) ? text : it->english;
}
std::string base_key_name(unsigned key) {
    if(!key) return translate("Atanmamış");
    if((key>='A' && key<='Z') || (key>='0' && key<='9')) return std::string(1,static_cast<char>(key));
    if(key>=VK_F1 && key<=VK_F24) return "F"+std::to_string(key-VK_F1+1);
    switch(key) {
    case VK_LEFT: return "←"; case VK_RIGHT: return "→";
    case VK_UP: return "↑"; case VK_DOWN: return "↓";
    case VK_RETURN: return "Enter"; case VK_SHIFT: return "Shift";
    case VK_SPACE: return translate("Boşluk");
    case VK_MBUTTON: return "Mouse 3";
    case VK_XBUTTON1: return "Mouse 4";
    case VK_XBUTTON2: return "Mouse 5";
    case VK_CONTROL: return "Ctrl"; case VK_MENU: return "Alt";
    }
    wchar_t wide[64];
    auto code=MapVirtualKeyW(key,MAPVK_VK_TO_VSC_EX);
    const LONG scan=(code&0xff)<<16 | ((code&0xff00) ? 1<<24 : 0);
    char utf8[128]{};
    if(GetKeyNameTextW(scan,wide,static_cast<int>(std::size(wide))) &&
        WideCharToMultiByte(CP_UTF8,0,wide,-1,utf8,sizeof(utf8),nullptr,nullptr)) return utf8;
    return "VK "+std::to_string(key);
}
std::string key_name(unsigned encoded) {
    if(!encoded) return translate("Atanmamış");
    std::string prefix;
    if(encoded & ModCtrl) prefix += "Ctrl + ";
    if(encoded & ModShift) prefix += "Shift + ";
    if(encoded & ModAlt) prefix += "Alt + ";
    return prefix + base_key_name(base_key(encoded));
}
bool key_combo_pressed(const victory_mod_frame* frame, unsigned encoded, bool strict_unmodified) {
    const unsigned vk = base_key(encoded);
    if(!vk || !frame->key_pressed(vk)) return false;
    const unsigned want = modifiers(encoded);
    const bool ctrl = frame->key_down(VK_CONTROL) != 0;
    const bool shift = frame->key_down(VK_SHIFT) != 0;
    const bool alt = frame->key_down(VK_MENU) != 0;
    if(want != 0 || strict_unmodified) {
        return ctrl == ((want & ModCtrl) != 0) &&
               shift == ((want & ModShift) != 0) &&
               alt == ((want & ModAlt) != 0);
    }
    return true;
}

constexpr float title_size = 30.0f;
constexpr float info_size = 19.0f;
constexpr float row_size = 24.0f;
constexpr float row_height = 38.0f;
constexpr float description_size = 17.0f;
constexpr float padding = 28.0f;
constexpr float notice_seconds = 6.0f;

uint32_t tone_color(victory_menu_tone tone) {
    return tone == VICTORY_MENU_GOOD ? 0x86EFACFF : (tone == VICTORY_MENU_BAD ? 0xFCA5A5FF : 0xFDE68AFF);
}

void draw_text(const victory_mod_frame* frame, float x, float y, float size, uint32_t color, const char* text) {
    frame->draw_text(x, y, size, color, text);
}

float text_width(const victory_mod_frame* frame, float size, const char* text) {
    float width = 0.0f;
    float height = 0.0f;
    frame->measure_text(size, text, &width, &height);
    return width;
}

// Calls into a mod. A fault drops everything that mod added instead of being hit again.
enum class call { activate, adjust, value, describe, visible, info };

struct call_arguments {
    int direction = 0;
    int large = 0;
    int repeat = 0;
    char* out = nullptr;
    size_t size = 0;
    const char* text = nullptr; // result of describe
    int visible = 1;            // result of visible
    void(VICTORY_MOD_CALL* info)(void*, char*, size_t) = nullptr;
};

bool guarded_call(call kind, const victory_menu_item* callbacks, void* user, call_arguments* arguments) {
    __try {
        switch (kind) {
        case call::activate:
            callbacks->on_activate(user);
            break;
        case call::adjust:
            callbacks->on_adjust(user, arguments->direction, arguments->large, arguments->repeat);
            break;
        case call::value:
            callbacks->value(user, arguments->out, arguments->size);
            break;
        case call::describe:
            arguments->text = callbacks->describe(user);
            break;
        case call::visible:
            arguments->visible = callbacks->visible(user);
            break;
        case call::info:
            arguments->info(user, arguments->out, arguments->size);
            break;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void* faulted_owner = nullptr;

bool call_mod(void* owner, call kind, const victory_menu_item* callbacks, void* user, call_arguments* arguments) {
    host::enter_mod(owner);
    const bool ok = guarded_call(kind, callbacks, user, arguments);
    host::leave_mod();
    if (!ok) {
        faulted_owner = owner;
        host::fault_mod(owner);
    }
    return ok;
}

void recount_owners() {
    several_owners = std::ranges::any_of(items, [](const Item& item) { return item.owner != items.front().owner; });
}

// Left/Right with hold-to-repeat. Returns the direction; *repeat says whether it is a held key.
int axis_input(const victory_mod_frame* frame, Repeat& state, int negative, int positive, bool* repeat) {
    *repeat = false;
    int direction = 0;
    if (frame->key_pressed(negative)) {
        direction = -1;
    } else if (frame->key_pressed(positive)) {
        direction = 1;
    }
    if (direction != 0) {
        state.direction = direction;
        state.timer = 0.4f;
        return direction;
    }
    const int held = frame->key_down(negative) ? -1 : (frame->key_down(positive) ? 1 : 0);
    if (held == 0 || held != state.direction) {
        state.direction = 0;
        return 0;
    }
    state.timer -= frame->delta_seconds;
    if (state.timer > 0.0f) {
        return 0;
    }
    state.timer = 0.06f;
    *repeat = true;
    return held;
}

void draw_notices(const victory_mod_frame* frame) {
    float y = 24.0f;
    for (auto& notice : notices) {
        notice.left -= frame->delta_seconds;
        draw_text(frame, 24.0f, y, 22.0f, notice.tone == VICTORY_MENU_GOOD ? 0x76E6A7FF : tone_color(notice.tone),
            notice.text.c_str());
        y += 30.0f;
    }
    std::erase_if(notices, [](const Notice& notice) { return notice.left <= 0.0f; });
}

struct Row {
    size_t item = 0;
    char value[256]{};
};

void draw_panel(const victory_mod_frame* frame, const std::vector<Row>& rows, const std::vector<std::string>& info_lines,
    const char* description) {
    targets.clear();
    hit_generation=generation; hit_width=frame->width; hit_height=frame->height;
    const char* title = several_owners ? translate("MODLAR") : items.front().owner_name.c_str();
    const float height = static_cast<float>(frame->height);
    const bool portrait = height >= 400.f;
    const float preferredWidth = std::clamp(frame->width * 0.58f, 520.f, 780.f);
    const float widthLimit = portrait ? (std::min)(preferredWidth, (height - 20.f) * .90f) : 480.f;
    const float width = (std::min)(widthLimit,static_cast<float>(frame->width)-20.f);
    if (width < 100.f || height < 100.f || selected >= rows.size()) return;
    const bool spacious = width >= 360.f && height >= 460.f;
    const float pad = spacious ? 22.f : 12.f;
    const float step = spacious ? 35.f : 26.f;
    const float value_size = spacious ? 20.f : 16.f;
    const float name_size = spacious ? 21.f : 17.f;
    const float room = width - 2*pad;
    const bool details = height >= 240.f;
    const size_t info_count = height >= 400.f ? (std::min)(size_t{3}, info_lines.size()) : 0;
    const float header = spacious ? 66.f : 39.f;
    const float footerHeight = (portrait ? 36.f : 21.f) + (details ? 58.f : 0.f) + 19.f*info_count;
    const auto& strip=items[rows.front().item].callbacks;
    const bool tabs=strip.tab_count && strip.tab_names && strip.active_tab;
    const size_t begin=tabs ? 1 : 0;
    const float tabsHeight=tabs ? (spacious ? 39.f : 27.f) : 0.f;
    const float fixed = header + tabsHeight + footerHeight;
    const auto& current = rows[selected];
    const float selected_width = text_width(frame,value_size,current.value);
    std::vector<std::string> lines;
    const float selectedRoom=room-(items[current.item].callbacks.on_adjust ? 54.f : 0.f);
    if ((!tabs || selected!=0) && selected_width > 0 && selected_width + 14 + text_width(frame,name_size,translate(items[current.item].label.c_str())) > selectedRoom) {
        std::string rest = current.value;
        while (!rest.empty()) {
            size_t end=0, space=0;
            while (end < rest.size()) {
                size_t next=end+1;
                while(next<rest.size() && (static_cast<unsigned char>(rest[next])&0xc0)==0x80) ++next;
                if(end && text_width(frame,value_size,rest.substr(0,next).c_str())>selectedRoom) break;
                if(rest[end]==' ') space=end;
                end=next;
            }
            if(end<rest.size() && space) end=space;
            lines.push_back(rest.substr(0,end));
            rest.erase(0,end);
            rest.erase(0,rest.find_first_not_of(' '));
        }
    }
    const float line_height=value_size+5;
    const size_t line_limit=static_cast<size_t>((std::max)(0.f,std::floor((height-fixed-step-12)/line_height)));
    if(lines.size()>line_limit) lines.resize(line_limit);
    const float extra = line_height*lines.size();
    const size_t capacity = static_cast<size_t>(std::clamp(std::floor((height-fixed-extra-12.f)/step),1.f,12.f));
    const size_t count = (std::min)(capacity, rows.size()-begin);
    const size_t max_first = rows.size() > count ? rows.size() - count : begin;
    list_first = std::clamp(list_first, begin, max_first);
    if (pending_scroll) {
        const ptrdiff_t shifted = static_cast<ptrdiff_t>(list_first) + pending_scroll;
        list_first = static_cast<size_t>(std::clamp<ptrdiff_t>(shifted, static_cast<ptrdiff_t>(begin), static_cast<ptrdiff_t>(max_first)));
        pending_scroll = 0;
        if (count && (selected < list_first || selected >= list_first + count)) {
            selected = std::clamp(selected, list_first, list_first + count - 1);
        }
    } else {
        if (selected >= begin && selected < list_first) list_first = selected;
        if (count && selected >= list_first + count) list_first = selected + 1 - count;
    }
    const size_t first = list_first;
    const float panel_h = (std::min)(height, (std::max)(portrait ? width*1.10f : 0.f, fixed + step * count + extra));
    const float rowGap = count && spacious ? (std::min)(12.f,(panel_h-fixed-extra-count*step)/count) : 0.f;
    const float rowPitch = step + rowGap;
    const float max_x = std::max(0.f,frame->width-width);
    const float max_y = std::max(0.f,height-panel_h);
    const float left = std::floor(panel_position.placed ? std::clamp(panel_position.x,0.f,max_x) : max_x/2.f);
    const float top = std::floor(panel_position.placed ? std::clamp(panel_position.y,0.f,max_y) : max_y/2.f);
    panel_bounds = {left, top, width, panel_h};
    const float x = left + pad, right = left + width - pad;
    auto fit = [&](std::string value, float px, float room) {
        if (text_width(frame, px, value.c_str()) <= room) return value;
        while (!value.empty()) {
            size_t cut = value.size() - 1;
            while (cut && (static_cast<unsigned char>(value[cut]) & 0xc0) == 0x80) --cut;
            value.resize(cut);
            if (text_width(frame, px, (value + "...").c_str()) <= room) return value + "...";
        }
        return std::string{};
    };
    constexpr uint32_t surface=0x101E2AFF, headerInk=0x183746FF;
    constexpr uint32_t shell=0xFFF1DAFF, lagoon=0x78D5CCFF, coral=0xFFAB88FF;
    const auto with_opacity=[](uint32_t color,int opacity) {
        const uint32_t alpha=static_cast<uint32_t>(std::lround((color&0xFF)*std::clamp(opacity,0,100)/100.0f));
        return (color&0xFFFFFF00u)|std::clamp(alpha,0u,255u);
    };
    const int opacity=100-std::clamp(preferences.transparency,0,100);
    const uint32_t surfaceBg=with_opacity(surface,opacity);
    const uint32_t headerBg=with_opacity(headerInk,opacity);
    frame->draw_rect(left,top,width,panel_h,surfaceBg);
    frame->draw_rect(left,top,width,header-4,headerBg);
    const float unit=spacious ? 3.f : 2.f;
    const float center=x+6*unit, horizon=top+(header-4)/2.f;
    constexpr int slices[]={5,9,11,12,11};
    for(int i=0;i<5;++i) {
        float length=slices[i]*unit;
        frame->draw_rect(center-length/2,horizon+(i-2)*unit*1.5f,length,unit,i<3?coral:lagoon);
    }
    char index[40];
    std::snprintf(index,sizeof(index),"%zu / %zu",selected+1,rows.size());
    targets.push_back({left,top,width,header-4,0,Hit::Drag,0});
    targets.push_back({right-22,top,32,header,0,Hit::Close,0});
    draw_text(frame,right-15,horizon-10,18,shell,"×");
    const float iw=text_width(frame,15,index);
    const float titleX=center+8*unit, titleSize=spacious ? 32.f : 21.f;
    draw_text(frame,titleX,horizon-titleSize/2,titleSize,shell,fit(title,titleSize,right-titleX-iw-45).c_str());
    draw_text(frame,right-iw-32,horizon-8,15,lagoon,index);
    float y=top+header;
    if(tabs) {
        const float cell=(width-10)/strip.tab_count;
        for(uint32_t t=0;t<strip.tab_count;++t) {
            const float tx=left+5+t*cell;
            Hit hit{tx,y,cell,tabsHeight,rows.front().item,Hit::Tab,static_cast<int>(t)};
            targets.push_back(hit);
            const bool active=*strip.active_tab==static_cast<int>(t);
            frame->draw_rect(tx,y,cell-2,tabsHeight-4,active ? with_opacity(0x28535EFF,opacity) : (hit.contains(pointer_x,pointer_y) ? headerBg : with_opacity(0x172E39FF,opacity)));
            if(active)frame->draw_rect(tx,y+tabsHeight-6,cell-2,2,selected==0 ? coral : lagoon);
            float size=spacious ? 16.f : 13.f;
            const char* name=translate(strip.tab_names[t]);
            const float measured=text_width(frame,size,name);
            if(measured>cell-6)size*= (cell-6)/measured;
            draw_text(frame,tx+(cell-text_width(frame,size,name))/2,y+(tabsHeight-4-size)/2,size,active ? shell : lagoon,name);
        }
        y+=tabsHeight;
    }
    for(size_t i=first;i<first+count;++i) {
        const bool mark=i==selected;
        Hit rowHit{left+5,y-2,width-10,rowPitch+(mark ? extra : 0),rows[i].item,Hit::Activate,0};
        targets.push_back(rowHit);
        if(!mark && rowHit.contains(pointer_x,pointer_y))
            frame->draw_rect(rowHit.x,rowHit.y,rowHit.w,rowHit.h-1,headerBg);
        if(mark) {
            frame->draw_rect(left+5,y-2,width-10,rowPitch+extra-1,with_opacity(0x234953FF,opacity));
            frame->draw_rect(left+5,y-2,3,rowPitch+extra-1,coral);
        }
        const auto label=translate(items[rows[i].item].label.c_str());
        const float label_width=text_width(frame,name_size,label);
        const bool adjustable=items[rows[i].item].callbacks.on_adjust!=nullptr;
        const float rowRoom=room-(adjustable ? 54.f : 0.f);
        const float valueRight=x+rowRoom;
        if(adjustable) {
            for(int dir : {-1,1}) {
                const float bx=right-(dir<0 ? 48.f : 23.f);
                Hit button{bx,y-2,23,rowPitch,rows[i].item,Hit::Adjust,dir};
                targets.push_back(button);
                frame->draw_rect(bx,y,23,rowPitch-5,button.contains(pointer_x,pointer_y) ? with_opacity(0x366270FF,opacity) : headerBg);
                draw_text(frame,bx+6,y+(rowPitch-19)/2,15,lagoon,dir<0 ? "−" : "+");
            }
        }
        const float value_room=rowRoom-(std::min)(label_width,room*.38f)-14;
        const bool stacked=mark && !lines.empty();
        const auto val=stacked ? std::string{} : fit(rows[i].value,value_size,value_room);
        const float vw=text_width(frame,value_size,val.c_str());
        const auto name=fit(label,name_size,vw ? rowRoom-vw-14 : rowRoom);
        draw_text(frame,x,y+rowGap/2,name_size,mark ? shell : 0xDCE8EBFF,name.c_str());
        if(!val.empty())draw_text(frame,valueRight-vw,y+rowGap/2,value_size,lagoon,val.c_str());
        if(stacked) {
            for(size_t n=0;n<lines.size();++n) {
                const float lw=text_width(frame,value_size,lines[n].c_str());
                draw_text(frame,valueRight-lw,y+rowGap/2+step+n*line_height,value_size,lagoon,lines[n].c_str());
            }
            y+=extra;
        }
        y+=rowPitch;
    }
    if(count && count < rows.size()-begin) {
        const float track=count*rowPitch+extra-3;
        const float thumb=track*count/(rows.size()-begin);
        frame->draw_rect(left+width-3,top+header+tabsHeight+(first-begin)*(track-thumb)/(rows.size()-begin-count),2,thumb,lagoon);
    }
    const float footer=top+panel_h-footerHeight;
    frame->draw_rect(left,footer,width,footerHeight,with_opacity(0x172E39FF,opacity));
    y=footer+(portrait ? 8.f : 3.f);
    if(details) {
        std::string rest=description;
        auto firstLine=fit(rest,15,room);
        if(portrait && firstLine!=rest && firstLine.size()>3) {
            size_t split=firstLine.rfind(' ',firstLine.size()-3);
            if(split!=std::string::npos && split>0) {
                draw_text(frame,x,y,15,0xCBD5E1FF,rest.substr(0,split).c_str());
                rest.erase(0,split+1);y+=18;
            }
        }
        draw_text(frame,x,y,15,0xCBD5E1FF,fit(rest,15,room).c_str());y+=20;
    }
    if(status!="Hazır" || !details) {
        draw_text(frame,x,y,14,tone_color(status_tone),fit(translate(status.c_str()),14,room).c_str());y+=18;
    }
    for(size_t i=0;i<info_count;++i){
        draw_text(frame,x,y,14,0xA7B0C0FF,fit(info_lines[i],14,room).c_str());y+=18;
    }
    if(details) {
        const auto shortcut=[&](ControlIndex i){return key_name(preferences.key(i));};
        const auto keys=shortcut(PreviousTab)+"/"+shortcut(NextTab)+" "+translate("Sekme")+"   "+
            shortcut(Up)+"/"+shortcut(Down)+" "+translate("Seç")+"   "+
            shortcut(Left)+"/"+shortcut(Right)+" "+translate("Ayarla")+"   "+shortcut(Activate)+" "+translate("Uygula");
        draw_text(frame,x,top+panel_h-20,14,0xA7B0C0FF,fit(keys,14,room).c_str());
    }
}

int VICTORY_MOD_CALL api_add_item(const victory_menu_item* item) {
    constexpr size_t required = offsetof(victory_menu_item, label) + sizeof(item->label);
    if (!item || item->struct_size < required || !item->label || !current_owner) {
        return 0;
    }
    Item added;
    added.owner = current_owner;
    added.label = item->label;
    // Only the part of the struct the mod knows about; later fields stay null.
    std::memcpy(&added.callbacks, item, (std::min)(static_cast<size_t>(item->struct_size), sizeof(added.callbacks)));
    added.description = added.callbacks.description ? added.callbacks.description : "";
    added.binding_id = added.callbacks.binding_id ? added.callbacks.binding_id : "";
    added.callbacks.label = nullptr; // the copies above are the ones used
    added.callbacks.description = nullptr;
    added.callbacks.binding_id = nullptr;
    added.owner_name = current_name;
    items.push_back(std::move(added));
    recount_owners();
    ++generation;
    return 1;
}

int VICTORY_MOD_CALL api_add_info(void(VICTORY_MOD_CALL* text)(void* user, char* out, size_t size), void* user) {
    if (!text || !current_owner) {
        return 0;
    }
    infos.push_back({current_owner, text, user});
    ++generation;
    return 1;
}

void VICTORY_MOD_CALL api_set_status(victory_menu_tone tone, const char* text) {
    status = text ? text : "";
    status_tone = tone;
    status_age = 0.0f;
    host::trace("event=status tone=" + std::to_string(tone) + " text=" + status);
    host::log(tone == VICTORY_MENU_BAD ? VICTORY_MOD_LOG_WARNING : VICTORY_MOD_LOG_INFO,
        ((current_name.empty() ? std::string("Menü") : current_name) + ": " + status).c_str());
}

void VICTORY_MOD_CALL api_notify(victory_menu_tone tone, const char* text) {
    notify(tone, text);
}

int VICTORY_MOD_CALL api_is_open() {
    return open ? 1 : 0;
}

struct SettingRow {
    void* owner;
    const int* current_page;
    int settings_page;
    std::string id;
};
std::list<SettingRow> setting_rows;
bool settings_visible() {
    return std::ranges::any_of(setting_rows,[](const SettingRow& row){return *row.current_page==row.settings_page;});
}
int VICTORY_MOD_CALL setting_visible(void* user) {
    const auto& row=*static_cast<SettingRow*>(user);
    return *row.current_page==row.settings_page;
}
void save_preferences(Preferences next) {
    if(save(file(),next)) preferences=std::move(next);
    else api_set_status(VICTORY_MENU_BAD,translate("Ayarlar kaydedilemedi"));
}
void VICTORY_MOD_CALL setting_activate(void* user) {
    const auto& row=*static_cast<SettingRow*>(user);
    if(row.id=="language") {
        auto next=preferences;
        next.english=!next.english;
        status="Hazır";
        save_preferences(std::move(next));
    } else if(row.id=="opacity") {
        auto next=preferences;
        next.transparency=next.transparency>=100 ? 0 : next.transparency+10;
        save_preferences(std::move(next));
    } else if(row.id=="close_on_outside") {
        auto next=preferences;
        next.close_on_outside_click=!next.close_on_outside_click;
        save_preferences(std::move(next));
    } else if(row.id=="version_display") {
        auto next=preferences;
        const int mode=(static_cast<int>(next.version_display)+1)%4;
        next.version_display=static_cast<VersionDisplay>(mode);
        save_preferences(std::move(next));
    } else if(row.id=="spam_protection") {
        auto next=preferences;
        next.spam_protection=!next.spam_protection;
        save_preferences(std::move(next));
    } else if(row.id=="update") {
        if(request_update) request_update();
    } else if(row.id=="reset") {
        Preferences next;
        next.english=preferences.english;
        next.transparency=preferences.transparency;
        next.close_on_outside_click=preferences.close_on_outside_click;
        next.spam_protection=preferences.spam_protection;
        next.version_display=preferences.version_display;
        save_preferences(std::move(next));
    } else {
        capture_binding=row.id;
        capture_armed=false;
        status="Bir tuşa bas. Esc iptal eder, Backspace işlem kısayolunu kaldırır.";
        status_tone=VICTORY_MENU_INFO;
        status_age=0;
    }
}
void VICTORY_MOD_CALL setting_adjust(void* user,int direction,int,int repeat) {
    const auto& row=*static_cast<SettingRow*>(user);
    if(row.id=="opacity") {
        auto next=preferences;
        next.transparency=std::clamp(next.transparency+direction*10,0,100);
        if(next.transparency!=preferences.transparency) save_preferences(std::move(next));
        return;
    }
    if(row.id=="version_display") {
        if(repeat) return;
        auto next=preferences;
        const int step=direction<0 ? 3 : 1;
        next.version_display=static_cast<VersionDisplay>((static_cast<int>(next.version_display)+step)%4);
        save_preferences(std::move(next));
        return;
    }
    if(!repeat) setting_activate(user);
}
void VICTORY_MOD_CALL setting_value(void* user,char* out,size_t n) {
    const auto& row=*static_cast<SettingRow*>(user);
    if(row.id=="language") {
        std::snprintf(out,n,"%s",preferences.english ? "English" : "Türkçe");
    } else if(row.id=="opacity") {
        std::snprintf(out,n,"< %d%% >",preferences.transparency);
    } else if(row.id=="close_on_outside") {
        std::snprintf(out,n,"%s",translate(preferences.close_on_outside_click ? "Açık" : "Kapalı"));
    } else if(row.id=="version_display") {
        const char* mode="Sadece açılışta";
        if(preferences.version_display==VersionDisplay::HideVersionAfterLoad) mode="Sürümü açılışta gizle";
        else if(preferences.version_display==VersionDisplay::Always) mode="Her zaman";
        else if(preferences.version_display==VersionDisplay::Off) mode="Kapalı";
        std::snprintf(out,n,"%s",translate(mode));
    } else if(row.id=="spam_protection") {
        std::snprintf(out,n,"%s",translate(preferences.spam_protection ? "Açık" : "Kapalı"));
    } else {
        const auto name=row.id==capture_binding ? std::string(translate("Tuş bekleniyor")) : key_name(preferences.key(row.id));
        std::snprintf(out,n,"%s",name.c_str());
    }
}
void VICTORY_MOD_CALL api_add_settings(const int* current_page,int settings_page) {
    if(!current_owner || !current_page || std::ranges::any_of(setting_rows,[](const SettingRow& row){return row.owner==current_owner;})) return;
    if(!preferences_loaded) { preferences=load(file()); preferences_loaded=true; }
    std::vector<std::pair<std::string,std::string>> actions;
    for(const auto& item : items)
        if(item.owner==current_owner && item.callbacks.on_activate && !item.binding_id.empty())
            actions.emplace_back(item.binding_id,item.label);
    const auto add=[&](const char* label,std::string id,const char* description) {
        setting_rows.push_back({current_owner,current_page,settings_page,std::move(id)});
        auto& row=setting_rows.back();
        victory_menu_item item{};
        item.struct_size=sizeof(item);
        item.label=label; item.description=description; item.user=&row;
        item.visible=setting_visible; item.on_activate=setting_activate;
        if(row.id!="reset" && row.id!="update") item.value=setting_value;
        if(row.id=="language" || row.id=="opacity" || row.id=="close_on_outside" || row.id=="version_display" || row.id=="spam_protection") item.on_adjust=setting_adjust;
        api_add_item(&item);
    };
    add("Dil","language","Menü dilini Türkçe ve İngilizce arasında değiştirir.");
    add("Menü saydamlığı","opacity","Menü arka planının saydamlığını ayarlar.");
    add("Dışarı tıklayınca kapat","close_on_outside","Menü dışına tıklandığında trainer penceresini kapatır.");
    add("Sol alt bilgi yazısı","version_display","Menü kapalıyken sol alttaki mod menüsü ve sürüm yazısının görünümünü seçer.");
    add("Spam koruması","spam_protection","Kapalıyken ışınlanma beklemesini ve aynı özelliğin art arda spamlama engelini kaldırır.");
    add("Tuşları sıfırla","reset","Menü tuşlarını varsayılana döndürür ve işlem kısayollarını kaldırır.");
    if(request_update) add("Güncellemeyi indir","update","Yeni sürüm varsa indirir. Kurulum oyun kapandıktan sonra yapılır.");
    for(auto control : controls) add(control.label,control.id,"Seç ve yeni tuşa bas (Ctrl/Shift/Alt kombinasyonu desteklenir).");
    for(const auto& [id,label] : actions) add(label.c_str(),id,"Seç ve yeni tuşa bas. Kısayol, işlemin seçili değerini uygular (Ctrl/Shift/Alt desteklenir).");
}

void capture_key(const victory_mod_frame* frame) {
    if(!capture_armed) {
        for(unsigned key=1;key<255;++key) if(frame->key_down(key)) return;
        capture_armed=true;
        return;
    }
    for(unsigned key=1;key<255;++key) {
        if(!frame->key_pressed(key)) continue;
        const bool is_action = capture_binding.starts_with("action.");
        if(key==VK_ESCAPE && !is_action) { capture_binding.clear(); status="Hazır"; return; }
        const bool remove=(key==VK_BACK || key==VK_ESCAPE) && is_action;
        if(!remove && !allowed(key)) continue;
        unsigned mods = 0;
        if(frame->key_down(VK_CONTROL)) mods |= ModCtrl;
        if(frame->key_down(VK_SHIFT)) mods |= ModShift;
        if(frame->key_down(VK_MENU)) mods |= ModAlt;
        const unsigned encoded = remove ? 0 : (mods | key);
        auto next=preferences;
        if(!next.set(capture_binding,encoded)) {
            api_set_status(VICTORY_MENU_BAD,translate("Bu tuş zaten atanmış"));
            return;
        }
        capture_binding.clear();
        status="Hazır";
        save_preferences(std::move(next));
        return;
    }
}

int VICTORY_MOD_CALL api_spam_protection_enabled() {
    return preferences.spam_protection ? 1 : 0;
}

const victory_menu_api menu_api = {
    sizeof(victory_menu_api),
    api_add_item,
    api_add_info,
    api_set_status,
    api_notify,
    api_is_open,
    translate,
    api_add_settings,
    api_spam_protection_enabled,
};

} // namespace

void set_current(void* owner, const char* name) {
    current_owner = owner;
    current_name = owner && name ? name : "";
}

void remove_owner(void* owner) {
    std::erase_if(items, [owner](const Item& item) { return item.owner == owner; });
    std::erase_if(setting_rows,[owner](const SettingRow& row){return row.owner==owner;});
    capture_binding.clear();
    std::erase_if(infos, [owner](const Info& info) { return info.owner == owner; });
    if (items.empty()) {
        open = false;
    }
    recount_owners();
    selected = 0;
    ++generation;
}

void notify(victory_menu_tone tone, const char* text) {
    if (!text || !*text) {
        return;
    }
    if (notices.size() >= 6) {
        notices.erase(notices.begin());
    }
    notices.push_back({tone, text, notice_seconds});
}

void configure_updates(const char* version,void (*request)()) {
    installed_version=version ? version : "";
    request_update=request;
}

void show_update(const update_feed::Event& event,bool manual) {
    const std::string route="v"+event.from+" → v"+event.to;
    const std::string target=" · v"+event.to;
    if(event.phase=="installed" && event.from!=event.to && event.to==installed_version) {
        update_pending=false;
        installed_transition=route;
        notify(VICTORY_MENU_GOOD,(std::string(translate("Güncelleme kuruldu"))+" · "+route).c_str());
    } else if(event.phase=="available") {
        update_pending=true;
        notify(VICTORY_MENU_INFO,(std::string(translate("Yeni sürüm var"))+target).c_str());
    } else if(event.phase=="downloading") {
        update_pending=true;
        notify(VICTORY_MENU_INFO,(std::string(translate("Güncelleme indiriliyor"))+target).c_str());
    } else if(event.phase=="downloaded") {
        update_pending=true;
        notify(VICTORY_MENU_GOOD,(std::string(translate("Güncelleme indirildi. Oyun kapanınca kurulacak"))+target).c_str());
    } else if(event.phase=="current" && manual) {
        update_pending=false;
        notify(VICTORY_MENU_GOOD,(std::string(translate("Trainer güncel"))+" · v"+event.from).c_str());
    } else if(event.phase=="failed") {
        update_pending=false;
        notify(VICTORY_MENU_BAD,translate("Güncelleme tamamlanamadı"));
    }
}

void pointer_input(float x, float y, bool click, int wheel, bool down, bool close_only) {
    pointer_x=x; pointer_y=y; pointer_click=click; wheel_steps=wheel; pointer_down=down;
    pointer_close_only=close_only;
}

bool is_open() { return open; }
int transparency_percent() { return preferences.transparency; }

void frame(const victory_mod_frame* frame) {
    auto clear_status = [] {
        status = "Hazır";
        status_tone = VICTORY_MENU_INFO;
    };
    if (status != "Hazır") {
        status_age += frame->delta_seconds;
        if (status_age >= 6.0f) clear_status();
    }
    draw_notices(frame);
    if (items.empty()) {
        return;
    }
    const bool capturing=!capture_binding.empty();
    if(capturing) capture_key(frame);
    const auto pressed=[&](ControlIndex key){return !capturing && key_combo_pressed(frame,preferences.key(key),false);};
    bool trace_selection=false;
    auto reset_interaction = [] {
        targets.clear(); horizontal={}; vertical={};
        panel_bounds={};
        panel_width_floor = 0.0f;
        panel_position.dragging=false;
    };
    auto close_panel = [&] {
        open=false;
        capture_binding.clear();
        reset_interaction();
    };
    if (pressed(Toggle) || (!capturing && frame->key_down(VK_CONTROL) && frame->key_pressed(VK_F5))) {
        host::trace(open ? "event=close input=keyboard" : "event=open input=keyboard");
        if(open) {
            close_panel();
            return;
        }
        open=true;
        trace_selection=true;
        reset_interaction();
    }
    const bool pointer_matches_layout=hit_generation==generation &&
        frame->width==hit_width && frame->height==hit_height;
    if(open && pointer_click && pointer_matches_layout && !panel_position.dragging && panel_bounds.w>0) {
        const bool close_button=std::ranges::any_of(targets,[](const Hit& hit) {
            return hit.kind==Hit::Close && hit.contains(pointer_x,pointer_y);
        });
        if(close_button || (preferences.close_on_outside_click && !panel_bounds.contains(pointer_x,pointer_y))) {
            host::trace(close_button ? "event=close input=button" : "event=close input=outside_click");
            close_panel();
            return;
        }
    }
    faulted_owner = nullptr;
    if(!capturing && (!open || !settings_visible())) {
        std::vector<std::pair<void*,victory_menu_item>> triggered;
        for(const auto& item : items) {
            if(item.binding_id.empty() || !item.callbacks.on_activate) continue;
            const auto key=preferences.key(item.binding_id);
            if(!key || !key_combo_pressed(frame,key,true)) continue;
            host::trace("event=activate input=shortcut key="+key_name(key)+" binding="+item.binding_id+" label="+translate(item.label.c_str()));
            triggered.emplace_back(item.owner,item.callbacks);
        }
        for(const auto& [owner,callbacks] : triggered) {
            call_mod(owner,call::activate,&callbacks,callbacks.user,nullptr);
            if(faulted_owner) {
                remove_owner(faulted_owner);
                faulted_owner=nullptr;
                break;
            }
        }
    }
    if (!open || !pointer_down) {
        if (panel_position.dragging) host::trace("event=drag_end input=mouse");
        panel_position.dragging=false;
    }
    if (panel_position.dragging) {
        panel_position.x=pointer_x-panel_position.grab_x;
        panel_position.y=pointer_y-panel_position.grab_y;
        panel_position.placed=true;
    }
    if (!open) {
        const bool show_bar=preferences.version_display==VersionDisplay::Always ||
            preferences.version_display==VersionDisplay::HideVersionAfterLoad ||
            (preferences.version_display==VersionDisplay::StartupOnly && !game_loaded);
        if(show_bar) {
            auto shortcut=key_name(preferences.key(Toggle))+"  "+translate("Mod menüsü");
            const bool show_version=!installed_version.empty() &&
                (preferences.version_display==VersionDisplay::Always || !game_loaded);
            if(show_version) shortcut+="  |  "+std::string(translate("Kurulu"))+" v"+installed_version;
            draw_text(frame, 24.0f, static_cast<float>(frame->height) - 36.0f, 18.0f, 0xA7B0C0FF, shortcut.c_str());
        }
        return;
    }

    faulted_owner = nullptr;
    const uint32_t seen = generation;
    static std::vector<Row> rows;
    auto collect_rows = [&] {
        rows.clear();
        for (size_t i = 0; i < items.size(); ++i) {
            call_arguments arguments;
            if (items[i].callbacks.visible) {
                call_mod(items[i].owner, call::visible, &items[i].callbacks, items[i].callbacks.user, &arguments);
            }
            if (arguments.visible) {
                rows.push_back({i, {}});
            }
        }
        const auto tabs=std::find_if(rows.begin(),rows.end(),[](const Row& r) { return items[r.item].callbacks.tab_count!=0; });
        if(tabs!=rows.end()) std::rotate(rows.begin(),tabs,tabs+1);
    };
    collect_rows();
    if (wheel_steps && panel_bounds.w>0 && panel_bounds.contains(pointer_x,pointer_y))
        host::trace("event=scroll input=mouse direction="+std::string(wheel_steps>0 ? "up" : "down")+
            " ticks="+std::to_string(wheel_steps));
    const int category_step = pressed(NextTab) - pressed(PreviousTab);
    if (category_step && !faulted_owner && !rows.empty() &&
        items[rows.front().item].callbacks.tab_count && items[rows.front().item].callbacks.on_adjust) {
        const auto& item = items[rows.front().item];
        const victory_menu_item tabs = item.callbacks;
        call_arguments arguments;
        arguments.direction = category_step;
        host::trace(category_step>0 ? "event=category input=keyboard direction=right" : "event=category input=keyboard direction=left");
        trace_selection=true;
        call_mod(item.owner, call::adjust, &tabs, tabs.user, &arguments);
        selected = 0;
        list_first = 0;
        pending_scroll = 0;
        sync_hover_after_scroll = false;
        targets.clear();
        clear_status();
        if (!faulted_owner && generation == seen) collect_rows();
    } else if (!capturing && !rows.empty() && !faulted_owner) {
        const auto previous_selection = selected;
        selected = (std::min)(selected, rows.size() - 1);
        bool held=false;
        int step=axis_input(frame,vertical,preferences.key(Up),preferences.key(Down),&held);
        bool activate=false;
        int adjust=0;
        const bool pointer_moved = (pointer_x != last_pointer_x || pointer_y != last_pointer_y) &&
            pointer_x >= 0 && pointer_y >= 0;
        last_pointer_x = pointer_x;
        last_pointer_y = pointer_y;
        if(!panel_position.dragging && pointer_matches_layout) {
            bool hit_any=false;
            for(auto h=targets.rbegin();h!=targets.rend();++h) {
                if(!h->contains(pointer_x,pointer_y))continue;
                hit_any=true;
                if(!pointer_click) {
                    if(wheel_steps && panel_bounds.w>0 && panel_bounds.contains(pointer_x,pointer_y)) {
                        pending_scroll = -wheel_steps;
                        sync_hover_after_scroll = true;
                    }
                    if((pointer_moved || sync_hover_after_scroll) && !capturing &&
                       (h->kind==Hit::Activate || h->kind==Hit::Adjust)) {
                        auto row=std::find_if(rows.begin(),rows.end(),[&](const Row& r){return r.item==h->item;});
                        if(row!=rows.end()) selected=static_cast<size_t>(row-rows.begin());
                        sync_hover_after_scroll = false;
                    }
                    break;
                }
                if(pointer_close_only || h->kind==Hit::Close)break;
                if(h->kind==Hit::Drag) {
                    step=0;
                    panel_position.grab_x=pointer_x-h->x;
                    panel_position.grab_y=pointer_y-h->y;
                    panel_position.dragging=pointer_down;
                    if(pointer_down) host::trace("event=drag_begin input=mouse");
                    break;
                }
                auto row=std::find_if(rows.begin(),rows.end(),[&](const Row& r){return r.item==h->item;});
                if(row==rows.end())break;
                step=0;
                selected=static_cast<size_t>(row-rows.begin());
                if(h->kind==Hit::Tab){adjust=h->argument-*items[h->item].callbacks.active_tab;list_first=0;}
                else if(h->kind==Hit::Adjust)adjust=h->argument;
                else activate=true;
                break;
            }
            if(!hit_any && wheel_steps && panel_bounds.w>0 && panel_bounds.contains(pointer_x,pointer_y)) {
                pending_scroll = -wheel_steps;
                sync_hover_after_scroll = true;
            }
            if(sync_hover_after_scroll && !wheel_steps) sync_hover_after_scroll = false;
        }
        if (step<0) {
            selected = selected == 0 ? rows.size() - 1 : selected - 1;
        }
        if (step>0) {
            selected = (selected + 1) % rows.size();
        }
        if (selected != previous_selection) clear_status();
        if (step || selected!=previous_selection) {
            trace_selection=true;
            host::trace("event=navigate input="+std::string(step ? "keyboard" : "mouse")+
                " direction="+(step<0 ? "up" : step>0 ? "down" : "select")+
                " from="+std::to_string(previous_selection+1)+" to="+std::to_string(selected+1));
        }
        // Copied: a callback may add rows, which moves the items.
        const auto& selected_item=items[rows[selected].item];
        const victory_menu_item chosen=selected_item.callbacks;
        void* const owner=selected_item.owner;
        bool repeat = false;
        const int keys=axis_input(frame,horizontal,preferences.key(Left),preferences.key(Right),&repeat);
        const int direction=adjust ? adjust : keys;
        const bool activate_selected=activate || pressed(Activate);
        if(direction || activate_selected) {
            const std::string item=" binding="+selected_item.binding_id+" label="+translate(selected_item.label.c_str());
            if (direction) host::trace("event=adjust input="+std::string(adjust ? "mouse" : "keyboard")+
                " direction="+(direction<0 ? "left" : "right")+" step="+std::to_string(direction)+
                " large="+std::to_string(frame->key_down(preferences.key(LargeStep))!=0)+
                " handled="+std::to_string(chosen.on_adjust!=nullptr)+item);
            if (activate_selected) host::trace("event=activate input="+std::string(activate ? "mouse" : "keyboard")+item);
            trace_selection=true;
        }
        if (direction && chosen.on_adjust) {
            call_arguments arguments;
            arguments.direction = direction;
            arguments.large = frame->key_down(preferences.key(LargeStep)) ? 1 : 0;
            arguments.repeat = repeat ? 1 : 0;
            call_mod(owner, call::adjust, &chosen, chosen.user, &arguments);
        }
        if (activate_selected && chosen.on_activate && !faulted_owner) {
            call_mod(owner, call::activate, &chosen, chosen.user, nullptr);
        }
        if(chosen.tab_count && (direction || activate_selected)) {
            targets.clear();
            if (!faulted_owner && generation==seen) collect_rows();
        }
    }

    // Texts, asked after the keys so the frame shows what they changed.
    static std::vector<std::string> info_lines;
    info_lines.clear();
    const char* description = "";
    if (generation == seen && !faulted_owner) {
        for (const auto& info : infos) {
            char line[160] = "";
            call_arguments arguments;
            arguments.out = line;
            arguments.size = sizeof(line);
            arguments.info = info.text;
            if (call_mod(info.owner, call::info, nullptr, info.user, &arguments) && line[0]) {
                line[sizeof(line) - 1] = '\0';
                info_lines.emplace_back(line);
            }
        }
        for (size_t i = 0; i < rows.size(); ++i) {
            const Item& item = items[rows[i].item];
            if (item.callbacks.value) {
                call_arguments arguments;
                arguments.out = rows[i].value;
                arguments.size = sizeof(rows[i].value);
                call_mod(item.owner, call::value, &item.callbacks, item.callbacks.user, &arguments);
                rows[i].value[sizeof(rows[i].value) - 1] = '\0';
            }
            if (i == selected) {
                description = item.description.c_str();
                call_arguments arguments;
                if (item.callbacks.describe &&
                    call_mod(item.owner, call::describe, &item.callbacks, item.callbacks.user, &arguments) &&
                    arguments.text && *arguments.text) {
                    description = arguments.text;
                }
            }
        }
    }
    if (faulted_owner) {
        host::log(VICTORY_MOD_LOG_ERROR, "Bir modun menüsü hata verdi. İlgili satırlar kaldırıldı.");
        remove_owner(faulted_owner);
        return;
    }
    if (generation != seen || rows.empty()) {
        return; // rows changed under us: draw the new set on the next frame
    }
    if (trace_selection && selected<rows.size()) {
        const auto& item=items[rows[selected].item];
        const auto& tabs=items[rows.front().item].callbacks;
        const char* category="";
        if (tabs.active_tab && tabs.tab_names && *tabs.active_tab>=0 && static_cast<uint32_t>(*tabs.active_tab)<tabs.tab_count)
            category=translate(tabs.tab_names[*tabs.active_tab]);
        host::trace("event=selection category="+std::string(category)+" row="+std::to_string(selected+1)+
            " binding="+item.binding_id+" label="+translate(item.label.c_str())+" value="+rows[selected].value);
    }
    draw_panel(frame, rows, info_lines, translate(description));
}

void set_game_loaded(bool loaded) {
    game_loaded = loaded;
}

const victory_menu_api* api() {
    return &menu_api;
}

} // namespace menu
