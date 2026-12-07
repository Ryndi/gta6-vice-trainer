#pragma once
#include <Windows.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <string_view>

namespace menu_preferences {
struct Control { const char* id; const char* label; unsigned key; };
enum ControlIndex { Toggle, PreviousTab, NextTab, Up, Down, Left, Right, Activate, LargeStep };
inline constexpr Control controls[] = {
    {"menu.toggle","Menüyü aç / kapat",VK_F5},
    {"menu.previous_tab","Önceki kategori",'Q'}, {"menu.next_tab","Sonraki kategori",'E'},
    {"menu.up","Yukarı seç",VK_UP}, {"menu.down","Aşağı seç",VK_DOWN},
    {"menu.left","Önceki değer",VK_LEFT}, {"menu.right","Sonraki değer",VK_RIGHT},
    {"menu.activate","Seçili işlemi uygula",VK_RETURN}, {"menu.large_step","Büyük adım",VK_SHIFT},
};

inline constexpr unsigned ModCtrl = 0x100u;
inline constexpr unsigned ModShift = 0x200u;
inline constexpr unsigned ModAlt = 0x400u;
inline constexpr unsigned ModMask = ModCtrl | ModShift | ModAlt;
inline constexpr unsigned base_key(unsigned encoded) { return encoded & 0xFFu; }
inline constexpr unsigned modifiers(unsigned encoded) { return encoded & ModMask; }

inline bool allowed(unsigned encoded) {
    if ((encoded & ~(0xFFu | ModMask)) != 0) return false;
    const unsigned key = base_key(encoded);
    return (key==VK_MBUTTON || key==VK_XBUTTON1 || key==VK_XBUTTON2 || (key>=VK_BACK && key<255)) &&
        key!=VK_ESCAPE && key!=VK_BACK && key!=VK_F9 &&
        key!=VK_LSHIFT && key!=VK_RSHIFT && key!=VK_LCONTROL && key!=VK_RCONTROL &&
        key!=VK_LMENU && key!=VK_RMENU;
}

enum class VersionDisplay : int { StartupOnly = 0, HideVersionAfterLoad = 1, Always = 2, Off = 3 };

struct Preferences {
    bool english=true;
    int transparency=0;
    bool close_on_outside_click=true;
    bool spam_protection=true;
    VersionDisplay version_display=VersionDisplay::StartupOnly;
    std::map<std::string,unsigned,std::less<>> keys;

    Preferences() { for (auto control : controls) keys.emplace(control.id,control.key); }
    unsigned key(std::string_view id) const {
        const auto it=keys.find(id);
        return it==keys.end() ? 0 : it->second;
    }
    unsigned key(ControlIndex index) const { return key(controls[index].id); }
    bool set(std::string_view id,unsigned value) {
        for (const auto& [other,key] : keys)
            if (other!=id && value && key==value) return false;
        keys.insert_or_assign(std::string(id),value);
        return true;
    }
};

inline std::filesystem::path file() {
    wchar_t appdata[32768];
    const auto size=GetEnvironmentVariableW(L"LOCALAPPDATA",appdata,static_cast<DWORD>(std::size(appdata)));
    if(!size || size>=std::size(appdata)) return {};
    return std::filesystem::path(appdata)/L"GTA6ViceTrainer"/L"settings.ini";
}

inline Preferences load(const std::filesystem::path& path) {
    Preferences prefs;
    std::ifstream input(path);
    std::string line;
    while(std::getline(input,line)) {
        const auto split=line.find('=');
        if(split==std::string::npos) continue;
        const auto id=line.substr(0,split);
        const auto text=line.substr(split+1);
        if(id=="language") { prefs.english=text=="en"; continue; }
        if(id=="close_on_outside") { prefs.close_on_outside_click=text!="0" && text!="false"; continue; }
        if(id=="spam_protection") { prefs.spam_protection=text!="0" && text!="false"; continue; }
        if(id=="version_display") {
            if(text=="hint_only") prefs.version_display=VersionDisplay::HideVersionAfterLoad;
            else if(text=="always") prefs.version_display=VersionDisplay::Always;
            else if(text=="off") prefs.version_display=VersionDisplay::Off;
            else prefs.version_display=VersionDisplay::StartupOnly;
            continue;
        }
        if(id=="transparency") {
            int value=0;
            const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),value);
            if(error==std::errc{} && end==text.data()+text.size()) prefs.transparency=std::clamp(value,0,100);
            continue;
        }
        if(id=="opacity") {
            int value=100;
            const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),value);
            if(error==std::errc{} && end==text.data()+text.size()) prefs.transparency=std::clamp(100-value,0,100);
            continue;
        }
        if(id.empty() || id.size()>80 || (!prefs.keys.contains(id) && !id.starts_with("action."))) continue;
        unsigned key=0;
        const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),key);
        if(error==std::errc{} && end==text.data()+text.size() &&
            (allowed(key) || (key==0 && id.starts_with("action.")))) prefs.keys[id]=key;
    }
    std::array<bool,2048> used{};
    for(const auto& [id,key] : prefs.keys) {
        if(!key) continue;
        if(key>=used.size() || used[key]) {
            Preferences defaults;
            defaults.english=prefs.english;
            defaults.transparency=prefs.transparency;
            defaults.close_on_outside_click=prefs.close_on_outside_click;
            defaults.spam_protection=prefs.spam_protection;
            defaults.version_display=prefs.version_display;
            return defaults;
        }
        used[key]=true;
    }
    return prefs;
}

inline bool save(const std::filesystem::path& path,const Preferences& prefs) {
    if(path.empty()) return false;
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(),error);
    if(error) return false;
    auto temporary=path;
    temporary+=L".tmp";
    std::ofstream output(temporary,std::ios::trunc);
    output << "language=" << (prefs.english ? "en" : "tr") << '\n';
    output << "transparency=" << prefs.transparency << '\n';
    output << "close_on_outside=" << (prefs.close_on_outside_click ? "1" : "0") << '\n';
    output << "spam_protection=" << (prefs.spam_protection ? "1" : "0") << '\n';
    output << "version_display=" << (prefs.version_display == VersionDisplay::HideVersionAfterLoad ? "hint_only"
        : (prefs.version_display == VersionDisplay::Always ? "always"
        : (prefs.version_display == VersionDisplay::Off ? "off" : "startup"))) << '\n';
    for(const auto& [id,key] : prefs.keys) output << id << '=' << key << '\n';
    output.close();
    if(output && MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return true;
    std::filesystem::remove(temporary,error);
    return false;
}
}
