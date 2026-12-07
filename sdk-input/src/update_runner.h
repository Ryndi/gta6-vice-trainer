#pragma once
#include <Windows.h>
#include <filesystem>
#include <fstream>
#include <string>
#include "host.h"

namespace update_runner {

inline std::string read_feed(const std::filesystem::path& path) {
    const auto handle=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(handle==INVALID_HANDLE_VALUE) return {};
    char buffer[4096];
    DWORD count=0;
    const bool ok=ReadFile(handle,buffer,sizeof(buffer),&count,nullptr)!=FALSE;
    CloseHandle(handle);
    return ok ? std::string(buffer,count) : std::string{};
}

class Runner {
    static constexpr ULONGLONG check_interval_ms=10ULL*60ULL*1000ULL;

    static ULONGLONG ms_until_next_ten_minutes() {
        SYSTEMTIME local{};
        GetLocalTime(&local);
        const ULONGLONG into_slot_ms =
            (static_cast<ULONGLONG>(local.wMinute % 10) * 60ULL + local.wSecond) * 1000ULL + local.wMilliseconds;
        ULONGLONG remaining = check_interval_ms - into_slot_ms;
        if (remaining < 5000ULL) remaining += check_interval_ms;
        return remaining;
    }
    std::filesystem::path folder_;
    std::filesystem::path feed_;
    HANDLE process_=nullptr;
    ULONGLONG next_poll_=0;
    ULONGLONG first_check_=0;
    size_t cursor_=0;
    bool manual_=false;
    bool terminal_=false;
    bool history_read_=false;
    update_feed::Event last_event_{};

    static void clear_zone_identifier(const std::filesystem::path& path) {
        const auto stream=path.wstring()+L":Zone.Identifier";
        DeleteFileW(stream.c_str());
    }

    static bool install_resource(HMODULE module,int id,const std::filesystem::path& path) {
        const auto resource=FindResourceW(module,MAKEINTRESOURCEW(id),MAKEINTRESOURCEW(10));
        if(!resource) return false;
        const auto bytes=LockResource(LoadResource(module,resource));
        const auto size=SizeofResource(module,resource);
        if(!bytes || !size) return false;
        const std::string_view content(static_cast<const char*>(bytes),size);
        std::ifstream installed(path,std::ios::binary);
        std::string existing((std::istreambuf_iterator<char>(installed)),{});
        installed.close();
        if(existing==content) {
            clear_zone_identifier(path);
            return true;
        }
        auto stage=path;
        stage+=L".stage";
        std::ofstream output(stage,std::ios::binary|std::ios::trunc);
        output.write(content.data(),static_cast<std::streamsize>(content.size()));
        output.close();
        if(output && MoveFileExW(stage.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
            clear_zone_identifier(path);
            return true;
        }
        DeleteFileW(stage.c_str());
        return false;
    }

public:
    ~Runner() { if(process_) CloseHandle(process_); }

    void configure(std::filesystem::path folder,HMODULE module) {
        folder_=std::move(folder);
        const auto helpers=folder_/L"updater";
        std::error_code error;
        std::filesystem::create_directories(helpers,error);
        if(!error && install_resource(module,201,helpers/L"Update.ps1") &&
            install_resource(module,202,helpers/L"ReleasePublicKey.xml")) {
            for(const auto& entry : std::filesystem::directory_iterator(helpers,error)) {
                if(!entry.is_regular_file(error)) continue;
                const auto name=entry.path().filename().wstring();
                if(name.starts_with(L"progress-") && name.ends_with(L".log")) {
                    std::filesystem::remove(entry.path(),error);
                }
            }
            first_check_=GetTickCount64()+3000;
        } else {
            folder_.clear();
        }
    }

    void start(bool manual) {
        if(manual) first_check_=GetTickCount64()+ms_until_next_ten_minutes();
        if(folder_.empty()) { if(manual) menu::show_update({"failed",{},{}},true); return; }
        if(process_) {
            if(manual) {
                manual_=true;
                if(!last_event_.phase.empty()) menu::show_update(last_event_,true);
            }
            return;
        }
        std::error_code error;
        const auto script=folder_ / L"updater" / L"Update.ps1";
        if(!std::filesystem::is_regular_file(script,error)) {
            if(manual) menu::show_update({"failed",{},{}},true);
            return;
        }
        clear_zone_identifier(script);
        clear_zone_identifier(folder_ / L"updater" / L"ReleasePublicKey.xml");
        wchar_t system[MAX_PATH];
        const auto length=GetSystemDirectoryW(system,static_cast<UINT>(std::size(system)));
        if(!length || length>=std::size(system)) {
            if(manual) menu::show_update({"failed",{},{}},true);
            return;
        }
        const auto powershell=std::filesystem::path(system)/L"WindowsPowerShell"/L"v1.0"/L"powershell.exe";
        const auto quote=[](const auto& path){return L"\""+path.wstring()+L"\"";};
        const auto pid=std::to_wstring(GetCurrentProcessId());
        feed_=script.parent_path()/(L"progress-"+pid+L"-"+std::to_wstring(GetTickCount64())+L".log");
        constexpr char version[] = TRAINER_VERSION;
        const std::wstring installed(version,version+sizeof(version)-1);
        auto args=quote(powershell)+L" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "+quote(script)+
            L" -InstalledVersion "+installed+L" -StatusPath "+quote(feed_);
        args+=L" -Mode Install -WaitForExit -HostProcessId "+pid+L" -LarpMods "+quote(folder_.parent_path());

        STARTUPINFOW startup{};
        startup.cb=sizeof(startup);
        PROCESS_INFORMATION info{};
        const DWORD base_flags=CREATE_NO_WINDOW|CREATE_NEW_PROCESS_GROUP;
        std::wstring command=args;
        BOOL created=CreateProcessW(powershell.c_str(),command.data(),nullptr,nullptr,FALSE,
            base_flags|CREATE_BREAKAWAY_FROM_JOB,nullptr,nullptr,&startup,&info);
        if(!created) {
            command=args;
            created=CreateProcessW(powershell.c_str(),command.data(),nullptr,nullptr,FALSE,
                base_flags,nullptr,nullptr,&startup,&info);
        }
        if(!created) {
            if(manual) menu::show_update({"failed",{},{}},true);
            return;
        }
        CloseHandle(info.hThread);
        process_=info.hProcess;
        cursor_=0;
        next_poll_=0;
        terminal_=false;
        manual_=manual;
        last_event_={};
    }

    void tick() {
        if(folder_.empty()) return;
        const auto now=GetTickCount64();
        if(!history_read_) {
            history_read_=true;
            const auto history_path=folder_/L"update-history.txt";
            const auto history=read_feed(history_path);
            if(auto installed=update_feed::parse(std::string_view(history).substr(0,history.find('\n')))) {
                menu::show_update(*installed,false);
                if(installed->to==TRAINER_VERSION) {
                    std::error_code error;
                    std::filesystem::remove(history_path,error);
                }
            }
        }
        if(first_check_ && now>=first_check_) {
            first_check_=now+ms_until_next_ten_minutes();
            if(!process_) start(false);
        }
        if(!process_ || now<next_poll_) return;
        next_poll_=now+200;
        const auto events=read_feed(feed_);
        for(auto end=events.find('\n',cursor_);end!=events.npos;end=events.find('\n',cursor_)) {
            const auto event=update_feed::parse(std::string_view(events).substr(cursor_,end-cursor_));
            cursor_=end+1;
            if(!event) continue;
            last_event_=*event;
            terminal_=event->phase=="current" || event->phase=="available" ||
                event->phase=="installed" || event->phase=="failed";
            menu::show_update(*event,manual_);
        }
        if(WaitForSingleObject(process_,0)==WAIT_OBJECT_0) {
            DWORD exit_code=0;
            GetExitCodeProcess(process_,&exit_code);
            CloseHandle(process_);
            process_=nullptr;
            if(!terminal_) {
                host::log(VICTORY_MOD_LOG_WARNING,("Updater exited unexpectedly (code "+std::to_string(exit_code)+")").c_str());
                if(manual_) menu::show_update({"failed",{},{}},true);
            }
            DeleteFileW(feed_.c_str());
        }
    }
};

}
