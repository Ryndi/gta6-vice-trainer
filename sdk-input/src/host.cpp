#include <Windows.h>
#include <TlHelp32.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <MinHook.h>
#include <imgui.h>
#include <imgui_impl_dx12.h>
#include <victory_mod_sdk.h>

#include "host.h"
#include "update_runner.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cwchar>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using ResizeBuffersFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using ResizeBuffers1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*, IUnknown* const*);
using CreateSwapChainFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using CreateSwapChainForHwndFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
    const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);
using D3D12CreateDeviceFn = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
using CreateDXGIFactory1Fn = HRESULT(WINAPI*)(REFIID, void**);

PresentFn original_present = nullptr;
Present1Fn original_present1 = nullptr;
ResizeBuffersFn original_resize_buffers = nullptr;
ResizeBuffers1Fn original_resize_buffers1 = nullptr;
CreateSwapChainFn original_create_swap_chain = nullptr;
CreateSwapChainForHwndFn original_create_swap_chain_for_hwnd = nullptr;
HMODULE host_module = nullptr;

std::mutex overlay_mutex;
std::atomic<HWND> render_title = nullptr;
std::atomic<unsigned> resizing_buffers = 0;
std::atomic_bool render_disabled = false;
std::chrono::steady_clock::time_point last_rendered{}; // Under overlay_mutex.
std::mutex log_mutex;
std::mutex trace_mutex;
std::string trace_buffer;
size_t trace_dropped=0;
std::atomic_bool stopping = false;
std::array<uint8_t, 256> current_keys{};
std::array<uint8_t, 256> previous_keys{};
std::array<uint8_t, 256> focus_key_presses{};
HWND frame_input_window = nullptr;
update_runner::Runner updater;

struct LoadedMod {
    HMODULE module = nullptr;
    const victory_mod_descriptor* descriptor = nullptr;
    bool enabled = true;
    std::filesystem::path path;
    std::filesystem::path image_copy;
    std::filesystem::file_time_type write_time{};
    std::vector<void*> hooks;
};

std::vector<LoadedMod> mods;
// Hooks installed while a mod callback runs are attributed to that mod (callbacks are serialized).
thread_local std::vector<void*>* hook_sink = nullptr;

std::filesystem::path host_path() {
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(host_module, path.data(), static_cast<DWORD>(path.size()));
    path.resize(length);
    return std::filesystem::path(path);
}

// The SDK's folder: beside the host DLL, named like it (%LOCALAPPDATA%\victory\mods\gta6-mod-sdk.dll
// -> %LOCALAPPDATA%\victory\mods\gta6-mod-sdk\). It holds the mod DLLs and the log. VIctory's
// native loader only loads the DLLs at the top of its mods folder, so it loads the host and the
// host loads these.
std::filesystem::path sdk_directory() {
    const std::filesystem::path host = host_path();
    return host.parent_path() / host.stem();
}

void flush_trace(bool force=false) {
    static ULONGLONG next_flush=0;
    const auto now=GetTickCount64();
    if (!force && now<next_flush) return;
    next_flush=now+250;
    std::string batch;
    {
        std::scoped_lock lock(trace_mutex);
        batch.swap(trace_buffer);
        if (trace_dropped) {
            batch+="event=trace_buffer_full dropped="+std::to_string(trace_dropped)+"\r\n";
            trace_dropped=0;
        }
    }
    if (batch.empty()) return;
    const auto directory=sdk_directory();
    const auto path=directory/L"trainer-trace.log";
    std::error_code error;
    const auto bytes=std::filesystem::file_size(path,error);
    if (!error && bytes+batch.size()>8*1024*1024)
        MoveFileExW(path.c_str(),(directory/L"trainer-trace.previous.log").c_str(),MOVEFILE_REPLACE_EXISTING);
    HANDLE file=CreateFileW(path.c_str(),FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (file!=INVALID_HANDLE_VALUE) {
        DWORD written=0;
        WriteFile(file,batch.data(),static_cast<DWORD>(batch.size()),&written,nullptr);
        CloseHandle(file);
    }
}

void VICTORY_MOD_CALL sdk_log(victory_mod_log_level level, const char* message) {
    const char* label = "INFO";
    if (level == VICTORY_MOD_LOG_WARNING) {
        label = "WARN";
    } else if (level == VICTORY_MOD_LOG_ERROR) {
        label = "ERROR";
    }
    const std::string line = std::string("[") + label + "] " + (message ? message : "") + "\r\n";
    OutputDebugStringA(("[gta6-mod-sdk] " + line).c_str());

    std::scoped_lock lock(log_mutex);
    const std::filesystem::path directory = sdk_directory();
    std::error_code ignored;
    std::filesystem::create_directories(directory, ignored);
    const std::filesystem::path log_path = directory / (host_path().stem().wstring() + L".log");
    HANDLE file = CreateFileW(
        log_path.c_str(),
        FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(file, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
        CloseHandle(file);
    }
}

uintptr_t VICTORY_MOD_CALL sdk_title_base() {
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
    if (snapshot == INVALID_HANDLE_VALUE) {
        return 0;
    }
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    uintptr_t result = 0;
    if (Module32FirstW(snapshot, &entry)) {
        do {
            const std::wstring name = entry.szModule;
            // The loader names the title image after itself: "victory-image-*.dll", or
            // "darner-image-*.dll" since its rename (v2026.12.01).
            if (name == L"larp-image-b99f876b74d4a77f.dll" || ((name.starts_with(L"victory-image-") || name.starts_with(L"darner-image-")) && name.ends_with(L".dll"))) {
                result = reinterpret_cast<uintptr_t>(entry.modBaseAddr);
                break;
            }
        } while (Module32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return result;
}

size_t image_size(uintptr_t base) {
    if (!base) {
        return 0;
    }
    __try {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
            return 0;
        }
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
            return 0;
        }
        return nt->OptionalHeader.SizeOfImage;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

size_t VICTORY_MOD_CALL sdk_title_size() {
    return image_size(sdk_title_base());
}

bool readable_protection(DWORD protection) {
    if ((protection & PAGE_GUARD) || (protection & PAGE_NOACCESS)) {
        return false;
    }
    const DWORD access = protection & 0xff;
    return access == PAGE_READONLY || access == PAGE_READWRITE || access == PAGE_WRITECOPY ||
        access == PAGE_EXECUTE_READ || access == PAGE_EXECUTE_READWRITE || access == PAGE_EXECUTE_WRITECOPY;
}

bool writable_protection(DWORD protection) {
    if ((protection & PAGE_GUARD) || (protection & PAGE_NOACCESS)) {
        return false;
    }
    const DWORD access = protection & 0xff;
    return access == PAGE_READWRITE || access == PAGE_WRITECOPY ||
        access == PAGE_EXECUTE_READWRITE || access == PAGE_EXECUTE_WRITECOPY;
}

bool range_has_protection(uintptr_t address, size_t size, bool (*accepts)(DWORD)) {
    if (!address || !size || size > UINTPTR_MAX - address) {
        return false;
    }

    const uintptr_t end = address + size;
    uintptr_t cursor = address;
    while (cursor < end) {
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQuery(reinterpret_cast<const void*>(cursor), &region, sizeof(region)) || region.State != MEM_COMMIT ||
            !accepts(region.Protect)) {
            return false;
        }
        const uintptr_t region_end = reinterpret_cast<uintptr_t>(region.BaseAddress) + region.RegionSize;
        if (region_end <= cursor) {
            return false;
        }
        cursor = std::min(end, region_end);
    }
    return true;
}

int VICTORY_MOD_CALL sdk_read_memory(uintptr_t address, void* output, size_t size) {
    if (!output || !range_has_protection(address, size, readable_protection)) {
        return 0;
    }
    __try {
        memcpy(output, reinterpret_cast<const void*>(address), size);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

int VICTORY_MOD_CALL sdk_write_memory(uintptr_t address, const void* data, size_t size) {
    if (!data || !range_has_protection(address, size, writable_protection)) {
        return 0;
    }
    __try {
        memcpy(reinterpret_cast<void*>(address), data, size);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

uintptr_t VICTORY_MOD_CALL sdk_scan_title(const uint8_t* pattern, const char* mask) {
    if (!pattern || !mask || !*mask) {
        return 0;
    }
    const uintptr_t base = sdk_title_base();
    const size_t size = image_size(base);
    const size_t pattern_size = strlen(mask);
    if (!base || pattern_size > size) {
        return 0;
    }

    const uintptr_t end = base + size;
    uintptr_t cursor = base;
    while (cursor < end) {
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQuery(reinterpret_cast<const void*>(cursor), &region, sizeof(region))) {
            break;
        }
        const uintptr_t region_start = std::max(cursor, reinterpret_cast<uintptr_t>(region.BaseAddress));
        const uintptr_t region_end = std::min(end, reinterpret_cast<uintptr_t>(region.BaseAddress) + region.RegionSize);
        if (region.State == MEM_COMMIT && readable_protection(region.Protect) && region_end - region_start >= pattern_size) {
            const auto* bytes = reinterpret_cast<const uint8_t*>(region_start);
            const size_t available = region_end - region_start;
            for (size_t i = 0; i <= available - pattern_size; ++i) {
                bool found = true;
                for (size_t j = 0; j < pattern_size; ++j) {
                    if (mask[j] == 'x' && bytes[i + j] != pattern[j]) {
                        found = false;
                        break;
                    }
                }
                if (found) {
                    return region_start + i;
                }
            }
        }
        cursor = region_end > cursor ? region_end : cursor + 0x1000;
    }
    return 0;
}

bool install_detour(void* target, void* detour, void** original) {
    if (!target || !detour || !original) {
        return false;
    }
    const MH_STATUS created = MH_CreateHook(target, detour, original);
    if (created != MH_OK) {
        return false;
    }
    if (MH_EnableHook(target) != MH_OK) {
        MH_RemoveHook(target);
        return false;
    }
    return true;
}

int VICTORY_MOD_CALL sdk_install_hook(void* target, void* detour, void** original) {
    if (!hook_sink) return 0;
    // Record ownership before enabling the detour, even when allocation fails.
    hook_sink->push_back(target);
    if (!install_detour(target, detour, original)) {
        hook_sink->pop_back();
        return 0;
    }
    return 1;
}

const victory_game_api* VICTORY_MOD_CALL sdk_game() {
    return game::api();
}

const victory_menu_api* VICTORY_MOD_CALL sdk_menu() {
    return menu::api();
}

const victory_mod_host_api host_api = {
    sizeof(victory_mod_host_api),
    VICTORY_MOD_SDK_ABI_VERSION,
    sdk_log,
    sdk_title_base,
    sdk_title_size,
    sdk_scan_title,
    sdk_install_hook,
    sdk_read_memory,
    sdk_write_memory,
    sdk_game,
    sdk_menu,
};

const victory_mod_descriptor* safe_query(victory_mod_query_fn query) {
    __try {
        const victory_mod_descriptor* descriptor = query();
        if (descriptor && descriptor->struct_size >= sizeof(victory_mod_descriptor) &&
            descriptor->abi_version == VICTORY_MOD_SDK_ABI_VERSION && descriptor->name)
            return descriptor;
        return nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool safe_on_load(void(VICTORY_MOD_CALL* callback)(const victory_mod_host_api*)) {
    __try {
        callback(&host_api);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool safe_on_frame(void(VICTORY_MOD_CALL* callback)(const victory_mod_frame*), const victory_mod_frame* frame) {
    __try {
        callback(frame);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

std::vector<std::filesystem::path> mod_paths() {
    const std::filesystem::path directory = sdk_directory();
    std::error_code error;
    std::vector<std::filesystem::path> paths;
    if (!std::filesystem::is_directory(directory, error)) {
        return paths;
    }
    for (const auto& entry : std::filesystem::directory_iterator(directory, error)) {
        if (!error && entry.is_regular_file() && entry.path().extension() == L".dll") {
            paths.push_back(entry.path());
        }
    }
    std::ranges::sort(paths);
    return paths;
}

bool safe_on_unload(void(VICTORY_MOD_CALL* callback)()) {
    __try {
        callback();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void disable_mod(LoadedMod& mod) noexcept {
    mod.enabled = false;
    // A disabled detour can still be returning on another thread. Leave its
    // trampoline and image mapped for the rest of the process.
    for (void* target : mod.hooks) {
        const MH_STATUS status = MH_DisableHook(target);
        if (status != MH_OK && status != MH_ERROR_DISABLED)
            OutputDebugStringA("gta6-mod-sdk: could not disable faulted mod detour\n");
    }
}

void release_mod_image(const LoadedMod& mod) {
    if (FreeLibrary(mod.module) && !mod.image_copy.empty())
        DeleteFileW(mod.image_copy.c_str());
}

constexpr std::wstring_view reload_prefix = L".trainer-reload-";

void clean_reload_images() {
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(sdk_directory(), error)) {
        const auto name = entry.path().filename().wstring();
        if (!name.starts_with(reload_prefix) || !name.ends_with(L".tmp")) continue;
        const wchar_t* digits = name.c_str() + reload_prefix.size();
        wchar_t* end = nullptr;
        const DWORD pid = std::wcstoul(digits, &end, 10);
        if (!pid || end == digits || *end != L'-') continue;
        HANDLE owner = OpenProcess(SYNCHRONIZE, FALSE, pid);
        const bool stopped = owner ? WaitForSingleObject(owner, 0) == WAIT_OBJECT_0 :
            GetLastError() == ERROR_INVALID_PARAMETER;
        if (owner) CloseHandle(owner);
        if (stopped) DeleteFileW(entry.path().c_str());
    }
}

bool load_mod(const std::filesystem::path& path, LoadedMod* out, bool replacement = false) {
    LoadedMod mod;
    mod.path = path;
    std::error_code error;
    mod.write_time = std::filesystem::last_write_time(path, error);
    if (error) return false;
    if (replacement) {
        static unsigned generation = 0; // The loader and reloader are serialized.
        const std::wstring copy = std::wstring(reload_prefix) + std::to_wstring(GetCurrentProcessId()) +
            L"-" + std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++generation) + L".tmp";
        mod.image_copy = path.parent_path() / copy;
        if (!CopyFileW(path.c_str(), mod.image_copy.c_str(), TRUE)) return false;
    }
    const auto& image = replacement ? mod.image_copy : path;
    HMODULE module = LoadLibraryExW(
        image.c_str(),
        nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) {
        if (replacement) DeleteFileW(image.c_str());
        sdk_log(VICTORY_MOD_LOG_ERROR, ("Could not load mod: " + path.filename().string()).c_str());
        return false;
    }
    mod.module = module;
    const auto query = reinterpret_cast<victory_mod_query_fn>(GetProcAddress(module, "victory_mod_query"));
    const victory_mod_descriptor* descriptor = query ? safe_query(query) : nullptr;
    if (!descriptor) {
        sdk_log(VICTORY_MOD_LOG_ERROR, ("Invalid mod ABI: " + path.filename().string()).c_str());
        release_mod_image(mod);
        return false;
    }

    mod.descriptor = descriptor;
    hook_sink = &mod.hooks;
    menu::set_current(module, descriptor->name);
    const bool loaded = !descriptor->on_load || safe_on_load(descriptor->on_load);
    menu::set_current(nullptr, nullptr);
    hook_sink = nullptr;
    if (!loaded) {
        disable_mod(mod);
        menu::remove_owner(module);
        sdk_log(VICTORY_MOD_LOG_ERROR, (std::string("Mod crashed in on_load: ") + descriptor->name).c_str());
        menu::notify(VICTORY_MENU_BAD, (std::string(descriptor->name) + " yüklenirken hata verdi").c_str());
    } else {
        const std::string version = descriptor->version ? descriptor->version : "unknown";
        sdk_log(VICTORY_MOD_LOG_INFO, (std::string("Loaded mod: ") + descriptor->name + " " + version).c_str());
        menu::notify(VICTORY_MENU_GOOD, (std::string(descriptor->name) + " " + version + " yüklendi").c_str());
    }
    *out = std::move(mod);
    return true;
}

void load_mods() {
    clean_reload_images();
    const auto paths = mod_paths();
    if (paths.empty()) {
        sdk_log(VICTORY_MOD_LOG_WARNING, "No mods found");
        return;
    }
    for (const auto& path : paths) {
        LoadedMod mod;
        if (load_mod(path, &mod)) {
            mods.push_back(std::move(mod));
        }
    }
}

// F9 validates and initializes an independent image before retiring the old
// one. SDK detours have no cross-thread quiescence contract, so hooked mods
// update on game restart. Runs with overlay_mutex held.
void reload_changed_mods() {
    sdk_log(VICTORY_MOD_LOG_INFO, "Hot reload requested");
    size_t reloaded = 0;
    for (auto& mod : mods) {
        std::error_code error;
        const auto now = std::filesystem::last_write_time(mod.path, error);
        if (error || now == mod.write_time) {
            continue;
        }
        mod.write_time = now;
        if (!mod.hooks.empty()) {
            menu::notify(VICTORY_MENU_INFO, "Kancalı mod için oyunu yeniden başlat");
            sdk_log(VICTORY_MOD_LOG_INFO, ("Restart required to replace hooked mod: " + mod.path.filename().string()).c_str());
            continue;
        }
        LoadedMod fresh;
        if (!load_mod(mod.path, &fresh, true) || !fresh.enabled) {
            sdk_log(VICTORY_MOD_LOG_ERROR, ("Hot reload rejected: " + mod.path.filename().string()).c_str());
            continue;
        }
        const bool retired = mod.enabled && mod.descriptor->on_unload && safe_on_unload(mod.descriptor->on_unload);
        menu::remove_owner(mod.module);
        if (retired) release_mod_image(mod);
        else sdk_log(VICTORY_MOD_LOG_WARNING, ("Previous mod image retained: " + mod.path.filename().string()).c_str());
        mod = std::move(fresh);
        ++reloaded;
    }
    for (const auto& path : mod_paths()) {
        const bool known = std::ranges::any_of(mods, [&](const LoadedMod& m) { return m.path == path; });
        LoadedMod mod;
        if (!known && load_mod(path, &mod)) {
            mods.push_back(std::move(mod));
            ++reloaded;
        }
    }
    sdk_log(VICTORY_MOD_LOG_INFO, ("Hot reload done: " + std::to_string(reloaded) + " mod(s) (re)loaded").c_str());
    if (reloaded == 0) {
        menu::notify(VICTORY_MENU_INFO, "Yuklenecek yeni mod yok");
    }
}

int VICTORY_MOD_CALL frame_key_pressed(uint32_t virtual_key);

// One frame for everything that draws or reads keys: the game bindings, each mod's on_frame, then
// the menu. Runs with overlay_mutex held.
void run_frame(const victory_mod_frame& frame) {
    game::frame(frame.delta_seconds);
    static const bool larp = GetModuleHandleW(L"larp.exe") != nullptr;
    if (frame_key_pressed(VK_F9) && (!larp || current_keys[VK_CONTROL])) {
        reload_changed_mods();
    }
    for (auto& mod : mods) {
        if (!mod.enabled || !mod.descriptor || !mod.descriptor->on_frame) {
            continue;
        }
        hook_sink = &mod.hooks;
        menu::set_current(mod.module, mod.descriptor->name);
        const bool ok = safe_on_frame(mod.descriptor->on_frame, &frame);
        menu::set_current(nullptr, nullptr);
        hook_sink = nullptr;
        if (!ok) {
            disable_mod(mod);
            menu::remove_owner(mod.module);
            sdk_log(VICTORY_MOD_LOG_ERROR, (std::string("Disabled mod after on_frame crash: ") + mod.descriptor->name).c_str());
        }
    }
    updater.tick();
    menu::set_game_loaded(game::api()->weapon_count() > 0);
    menu::frame(&frame);
}

void VICTORY_MOD_CALL frame_draw_text(float x, float y, float size, uint32_t color, const char* text) {
    if (!text || !ImGui::GetCurrentContext()) {
        return;
    }
    const ImU32 imgui_color = IM_COL32(
        (color >> 24) & 0xff,
        (color >> 16) & 0xff,
        (color >> 8) & 0xff,
        color & 0xff);
    ImGui::GetForegroundDrawList()->AddText(ImGui::GetFont(), size, ImVec2(x, y), imgui_color, text);
}

void VICTORY_MOD_CALL frame_draw_rect(float x, float y, float width, float height, uint32_t color) {
    if (!ImGui::GetCurrentContext() || width <= 0.0f || height <= 0.0f) {
        return;
    }
    const ImU32 imgui_color = IM_COL32(
        (color >> 24) & 0xff,
        (color >> 16) & 0xff,
        (color >> 8) & 0xff,
        color & 0xff);
    ImGui::GetForegroundDrawList()->AddRectFilled(ImVec2(x, y), ImVec2(x + width, y + height), imgui_color);
}

void VICTORY_MOD_CALL frame_measure_text(float size, const char* text, float* width, float* height) {
    if (width) {
        *width = 0.0f;
    }
    if (height) {
        *height = 0.0f;
    }
    if (!text || !ImGui::GetCurrentContext()) {
        return;
    }
    ImFont* font = ImGui::GetFont();
    const ImVec2 base = ImGui::CalcTextSize(text);
    const float scale = size / font->FontSize;
    if (width) {
        *width = base.x * scale;
    }
    if (height) {
        *height = base.y * scale;
    }
}

int VICTORY_MOD_CALL frame_key_down(uint32_t virtual_key) {
    return virtual_key < current_keys.size() && current_keys[virtual_key] &&
        frame_input_window && GetForegroundWindow() == frame_input_window ? 1 : 0;
}

int VICTORY_MOD_CALL frame_key_pressed(uint32_t virtual_key) {
    return virtual_key < current_keys.size() && !previous_keys[virtual_key] &&
        (current_keys[virtual_key] || focus_key_presses[virtual_key]) &&
        frame_input_window && GetForegroundWindow() == frame_input_window ? 1 : 0;
}

void poll_keys() {
    previous_keys = current_keys;
    for (size_t key = 0; key < current_keys.size(); ++key) {
        current_keys[key] = (GetAsyncKeyState(static_cast<int>(key)) & 0x8000) != 0;
    }
}

struct FrameResources {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12Resource> back_buffer;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
    UINT64 fence_value = 0;
};

class Overlay {
public:
    bool initialize(IDXGISwapChain* swap_chain, ID3D12CommandQueue* queue) {
        DXGI_SWAP_CHAIN_DESC desc{};
        if (FAILED(swap_chain->GetDesc(&desc)) || desc.BufferCount == 0 ||
            FAILED(swap_chain->GetDevice(IID_PPV_ARGS(&device_)))) {
            return false;
        }
        queue_ = queue;
        swap_chain->QueryInterface(IID_PPV_ARGS(&swap_chain_));
        if (!swap_chain_) {
            return false;
        }

        format_ = desc.BufferDesc.Format;
        window_ = desc.OutputWindow;
        width_ = desc.BufferDesc.Width;
        height_ = desc.BufferDesc.Height;

        D3D12_DESCRIPTOR_HEAP_DESC rtv_desc{};
        rtv_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        rtv_desc.NumDescriptors = desc.BufferCount;
        if (FAILED(device_->CreateDescriptorHeap(&rtv_desc, IID_PPV_ARGS(&rtv_heap_)))) {
            return false;
        }
        D3D12_DESCRIPTOR_HEAP_DESC srv_desc{};
        srv_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        srv_desc.NumDescriptors = 1;
        srv_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if (FAILED(device_->CreateDescriptorHeap(&srv_desc, IID_PPV_ARGS(&srv_heap_)))) {
            return false;
        }

        const UINT rtv_step = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
        frames_.resize(desc.BufferCount);
        for (UINT i = 0; i < desc.BufferCount; ++i) {
            auto& frame = frames_[i];
            if (FAILED(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&frame.allocator))) ||
                FAILED(swap_chain_->GetBuffer(i, IID_PPV_ARGS(&frame.back_buffer)))) {
                return false;
            }
            frame.rtv = rtv;
            device_->CreateRenderTargetView(frame.back_buffer.Get(), nullptr, frame.rtv);
            rtv.ptr += rtv_step;
        }

        if (FAILED(device_->CreateCommandList(
                0,
                D3D12_COMMAND_LIST_TYPE_DIRECT,
                frames_[0].allocator.Get(),
                nullptr,
                IID_PPV_ARGS(&command_list_))) ||
            FAILED(command_list_->Close()) ||
            FAILED(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)))) {
            return false;
        }
        fence_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!fence_event_) {
            return false;
        }

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGui::StyleColorsDark();
        ImGuiIO& io = ImGui::GetIO();
        wchar_t windows[MAX_PATH]{};
        if (GetWindowsDirectoryW(windows, MAX_PATH)) {
            const auto font = std::filesystem::path(windows) / L"Fonts" / L"segoeui.ttf";
            if (std::filesystem::exists(font)) {
                static const ImWchar ranges[]={0x20,0x024F,0x2190,0x2193,0};
                io.Fonts->AddFontFromFileTTF(font.string().c_str(),20.f,nullptr,ranges);
            }
        }
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;

        ImGui_ImplDX12_InitInfo info{};
        info.Device = device_.Get();
        info.CommandQueue = queue_.Get();
        info.NumFramesInFlight = static_cast<int>(frames_.size());
        info.RTVFormat = format_;
        info.DSVFormat = DXGI_FORMAT_UNKNOWN;
        info.SrvDescriptorHeap = srv_heap_.Get();
        info.LegacySingleSrvCpuDescriptor = srv_heap_->GetCPUDescriptorHandleForHeapStart();
        info.LegacySingleSrvGpuDescriptor = srv_heap_->GetGPUDescriptorHandleForHeapStart();
        if (!ImGui_ImplDX12_Init(&info)) {
            ImGui::DestroyContext();
            return false;
        }

        last_frame_ = std::chrono::steady_clock::now();
        initialized_ = true;
        sdk_log(VICTORY_MOD_LOG_INFO, "Overlay initialized");
        return true;
    }

    ~Overlay() {
        if (initialized_) {
            ImGui_ImplDX12_Shutdown();
            ImGui::DestroyContext();
        }
        if (fence_event_) {
            CloseHandle(fence_event_);
        }
    }

    bool matches(IDXGISwapChain* swap_chain) const {
        ComPtr<IDXGISwapChain3> candidate;
        swap_chain->QueryInterface(IID_PPV_ARGS(&candidate));
        return candidate.Get() == swap_chain_.Get();
    }

    HWND window() const { return window_; }
    void clear_focus() { had_focus_ = false; }

    bool drain() {
        if (next_fence_value_ == 0 || FAILED(device_->GetDeviceRemovedReason())) return true;
        if (submission_unsynchronized_ && FAILED(queue_->Signal(fence_.Get(), next_fence_value_))) {
            return FAILED(device_->GetDeviceRemovedReason());
        }
        return wait_for_fence(next_fence_value_) || FAILED(device_->GetDeviceRemovedReason());
    }

    bool render() {
        if (!initialized_) {
            return false;
        }
        const UINT index = swap_chain_->GetCurrentBackBufferIndex();
        if (index >= frames_.size()) {
            return false;
        }
        auto& resources = frames_[index];
        if (!wait_for_fence(resources.fence_value) || FAILED(resources.allocator->Reset()) ||
            FAILED(command_list_->Reset(resources.allocator.Get(), nullptr))) {
            return false;
        }

        DXGI_SWAP_CHAIN_DESC desc{};
        if (SUCCEEDED(swap_chain_->GetDesc(&desc))) {
            width_ = desc.BufferDesc.Width;
            height_ = desc.BufferDesc.Height;
        }
        if (width_ == 0 || height_ == 0) {
            command_list_->Close();
            return true;
        }

        const auto now = std::chrono::steady_clock::now();
        const float delta = std::clamp(
            std::chrono::duration<float>(now - last_frame_).count(),
            1.0f / 240.0f,
            0.1f);
        last_frame_ = now;

        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(static_cast<float>(width_), static_cast<float>(height_));
        io.DeltaTime = delta;
        ImGui_ImplDX12_NewFrame();
        ImGui::NewFrame();
        const bool focused = desc.OutputWindow && desc.OutputWindow == GetForegroundWindow();
        frame_input_window = focused ? desc.OutputWindow : nullptr;
        if (focused) {
            poll_keys();
            if (!had_focus_) previous_keys = current_keys;
        } else {
            previous_keys = current_keys;
            current_keys.fill(0);
        }
        had_focus_ = focused;

        const victory_mod_frame frame = {
            sizeof(victory_mod_frame),
            width_,
            height_,
            delta,
            frame_draw_text,
            frame_measure_text,
            frame_key_down,
            frame_key_pressed,
            frame_draw_rect,
        };
        POINT cursor{};
        RECT client{};
        const int primary = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
        if (focused && GetCursorPos(&cursor) &&
            ScreenToClient(desc.OutputWindow,&cursor) && GetClientRect(desc.OutputWindow,&client) &&
            client.right>0 && client.bottom>0) {
            menu::pointer_input(cursor.x*float(width_)/client.right,cursor.y*float(height_)/client.bottom,
                frame_key_pressed(primary)!=0,0,frame_key_down(primary)!=0);
        } else menu::pointer_input(-1,-1,false,0);
        run_frame(frame);
        ImGui::Render();

        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = resources.back_buffer.Get();
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        command_list_->ResourceBarrier(1, &barrier);
        command_list_->OMSetRenderTargets(1, &resources.rtv, FALSE, nullptr);
        ID3D12DescriptorHeap* heaps[] = {srv_heap_.Get()};
        command_list_->SetDescriptorHeaps(1, heaps);
        ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), command_list_.Get());
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        command_list_->ResourceBarrier(1, &barrier);

        if (FAILED(command_list_->Close())) {
            return false;
        }
        ID3D12CommandList* lists[] = {command_list_.Get()};
        queue_->ExecuteCommandLists(1, lists);
        resources.fence_value = ++next_fence_value_;
        submission_unsynchronized_ = FAILED(queue_->Signal(fence_.Get(), resources.fence_value));
        return !submission_unsynchronized_;
    }

private:
    bool wait_for_fence(UINT64 value) const {
        if (value == 0 || fence_->GetCompletedValue() >= value) return true;
        return SUCCEEDED(fence_->SetEventOnCompletion(value, fence_event_)) &&
            WaitForSingleObject(fence_event_, 2000) == WAIT_OBJECT_0 && fence_->GetCompletedValue() >= value;
    }

    bool initialized_ = false;
    bool had_focus_ = false;
    bool submission_unsynchronized_ = false;
    HWND window_ = nullptr;
    UINT width_ = 0;
    UINT height_ = 0;
    DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
    UINT64 next_fence_value_ = 0;
    HANDLE fence_event_ = nullptr;
    std::chrono::steady_clock::time_point last_frame_{};
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<IDXGISwapChain3> swap_chain_;
    ComPtr<ID3D12DescriptorHeap> rtv_heap_;
    ComPtr<ID3D12DescriptorHeap> srv_heap_;
    ComPtr<ID3D12GraphicsCommandList> command_list_;
    ComPtr<ID3D12Fence> fence_;
    std::vector<FrameResources> frames_;
};

std::unique_ptr<Overlay> overlay;

void retire_overlay() {
    if (!overlay) return;
    if (overlay->drain()) {
        overlay.reset();
    } else {
        // D3D12 requires submitted resources to stay alive until their fence completes.
        // Leave them with the process if the GPU can no longer confirm completion.
        (void)overlay.release();
        ImGui::SetCurrentContext(nullptr);
        render_disabled = true;
        sdk_log(VICTORY_MOD_LOG_ERROR, "D3D12 fence did not complete; retaining overlay resources until process exit");
    }
}

// DXGI owns the queue association and releases it with the swap chain.
constexpr GUID present_queue_key{0xf057f199, 0x9600, 0x4bb7, {0xb9, 0x15, 0xd0, 0xa2, 0x04, 0x63, 0x32, 0x4b}};

ComPtr<ID3D12CommandQueue> supported_queue(IUnknown* device) {
    ComPtr<ID3D12CommandQueue> queue;
    if (!device || FAILED(device->QueryInterface(IID_PPV_ARGS(&queue)))) return nullptr;
    const auto desc = queue->GetDesc();
    if (desc.Type != D3D12_COMMAND_LIST_TYPE_DIRECT || desc.NodeMask > 1) return nullptr;
    return queue;
}

ComPtr<ID3D12CommandQueue> queue_for(IDXGISwapChain* swap_chain) {
    ComPtr<ID3D12CommandQueue> queue;
    UINT size = sizeof(ID3D12CommandQueue*);
    if (FAILED(swap_chain->GetPrivateData(present_queue_key, &size, queue.GetAddressOf()))) return nullptr;
    return queue;
}

void remember_present_queue(IDXGISwapChain* swap_chain, IUnknown* device) {
    if (!render_disabled && swap_chain) {
        const auto queue = supported_queue(device);
        if (queue) swap_chain->SetPrivateDataInterface(present_queue_key, queue.Get());
    }
}

HRESULT STDMETHODCALLTYPE hook_create_swap_chain(IDXGIFactory* factory, IUnknown* device, DXGI_SWAP_CHAIN_DESC* desc,
    IDXGISwapChain** swap_chain) {
    const auto result = original_create_swap_chain(factory, device, desc, swap_chain);
    if (SUCCEEDED(result) && swap_chain) remember_present_queue(*swap_chain, device);
    return result;
}

HRESULT STDMETHODCALLTYPE hook_create_swap_chain_for_hwnd(IDXGIFactory2* factory, IUnknown* device, HWND window,
    const DXGI_SWAP_CHAIN_DESC1* desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen, IDXGIOutput* output,
    IDXGISwapChain1** swap_chain) {
    const auto result = original_create_swap_chain_for_hwnd(factory, device, window, desc, fullscreen, output, swap_chain);
    if (SUCCEEDED(result) && swap_chain) remember_present_queue(*swap_chain, device);
    return result;
}

void render_during_present(IDXGISwapChain* swap_chain, UINT flags) {
    const HWND title = render_title;
    if (!title || render_disabled || resizing_buffers || (flags & (DXGI_PRESENT_TEST | DXGI_PRESENT_DO_NOT_WAIT)) ||
        GetForegroundWindow() != title) return;
    DXGI_SWAP_CHAIN_DESC desc{};
    if (FAILED(swap_chain->GetDesc(&desc)) || desc.OutputWindow != title) return;
    std::scoped_lock lock(overlay_mutex);
    if (render_disabled || resizing_buffers || render_title != title || GetForegroundWindow() != title) return;

    const auto queue = queue_for(swap_chain);
    if (!queue) return;
    if (overlay && !overlay->matches(swap_chain)) {
        if (std::chrono::steady_clock::now() - last_rendered < std::chrono::seconds(1)) return;
        retire_overlay();
        if (render_disabled) return;
    }
    if (!overlay) {
        auto candidate = std::make_unique<Overlay>();
        if (!candidate->initialize(swap_chain, queue.Get())) {
            render_disabled = true;
            return;
        }
        overlay = std::move(candidate);
    }
    if (overlay->render()) {
        last_rendered = std::chrono::steady_clock::now();
    } else {
        sdk_log(VICTORY_MOD_LOG_ERROR, "D3D12 overlay rendering failed");
        render_disabled = true;
    }
}

struct PresentScope {
    const bool outer = depth++ == 0;
    static inline thread_local unsigned depth = 0;
    ~PresentScope() { --depth; }
};

HRESULT STDMETHODCALLTYPE hook_present(IDXGISwapChain* swap_chain, UINT sync_interval, UINT flags) {
    const PresentScope present;
    if (present.outer) render_during_present(swap_chain, flags);
    return original_present(swap_chain, sync_interval, flags);
}

HRESULT STDMETHODCALLTYPE hook_present1(IDXGISwapChain1* swap_chain, UINT sync_interval, UINT flags,
    const DXGI_PRESENT_PARAMETERS* parameters) {
    const PresentScope present;
    if (present.outer && (!parameters || (parameters->DirtyRectsCount == 0 && !parameters->pScrollRect && !parameters->pScrollOffset))) {
        render_during_present(swap_chain, flags);
    }
    return original_present1(swap_chain, sync_interval, flags, parameters);
}

class ResizeScope {
public:
    explicit ResizeScope(IDXGISwapChain* swap_chain) {
        ++resizing_buffers;
        std::scoped_lock lock(overlay_mutex);
        if (overlay && overlay->matches(swap_chain)) retire_overlay();
    }

    ~ResizeScope() { --resizing_buffers; }
    ResizeScope(const ResizeScope&) = delete;
    ResizeScope& operator=(const ResizeScope&) = delete;
};

HRESULT STDMETHODCALLTYPE hook_resize_buffers(
    IDXGISwapChain* swap_chain,
    UINT buffer_count,
    UINT width,
    UINT height,
    DXGI_FORMAT format,
    UINT flags) {
    const ResizeScope resizing(swap_chain);
    return original_resize_buffers(swap_chain, buffer_count, width, height, format, flags);
}

HRESULT STDMETHODCALLTYPE hook_resize_buffers1(IDXGISwapChain3* swap_chain, UINT buffer_count, UINT width, UINT height,
    DXGI_FORMAT format, UINT flags, const UINT* node_masks, IUnknown* const* queues) {
    const ResizeScope resizing(swap_chain);
    const auto result = original_resize_buffers1(swap_chain, buffer_count, width, height, format, flags, node_masks, queues);
    if (FAILED(result) || !queue_for(swap_chain)) return result;

    // The argument list can reassign each buffer to a different present queue.
    // Only a single queue on the default node fits the overlay's resource model.
    auto common = buffer_count && queues && node_masks ? supported_queue(queues[0]) : nullptr;
    for (UINT i = 0; common && i < buffer_count; ++i) {
        if (node_masks[i] != 1 || supported_queue(queues[i]).Get() != common.Get()) common.Reset();
    }
    if (FAILED(swap_chain->SetPrivateDataInterface(present_queue_key, common.Get()))) render_disabled = true;
    return result;
}

bool install_render_hooks() {
    const HMODULE d3d12 = LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const HMODULE dxgi = LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!d3d12 || !dxgi) return false;

    const auto create_device = reinterpret_cast<D3D12CreateDeviceFn>(GetProcAddress(d3d12, "D3D12CreateDevice"));
    const auto create_factory = reinterpret_cast<CreateDXGIFactory1Fn>(GetProcAddress(dxgi, "CreateDXGIFactory1"));
    if (!create_device || !create_factory) {
        return false;
    }

    ComPtr<ID3D12Device> device;
    ComPtr<IDXGIFactory2> factory;
    ComPtr<ID3D12CommandQueue> queue;
    if (FAILED(create_device(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) ||
        FAILED(create_factory(IID_PPV_ARGS(&factory)))) {
        return false;
    }
    D3D12_COMMAND_QUEUE_DESC queue_desc{};
    queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)))) {
        return false;
    }

    HWND window = CreateWindowExW(0, L"STATIC", L"VictoryModSDKHook", WS_OVERLAPPED, 0, 0, 8, 8, nullptr, nullptr, nullptr, nullptr);
    if (!window) {
        return false;
    }
    DXGI_SWAP_CHAIN_DESC1 swap_desc{};
    swap_desc.Width = 8;
    swap_desc.Height = 8;
    swap_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swap_desc.SampleDesc.Count = 1;
    swap_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swap_desc.BufferCount = 2;
    swap_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> swap_chain;
    const HRESULT swap_result = factory->CreateSwapChainForHwnd(queue.Get(), window, &swap_desc, nullptr, nullptr, &swap_chain);
    DestroyWindow(window);
    if (FAILED(swap_result)) {
        return false;
    }
    ComPtr<IDXGISwapChain3> swap_chain3;
    if (FAILED(swap_chain.As(&swap_chain3))) return false;
    void** swap_vtable = *reinterpret_cast<void***>(swap_chain3.Get());
    void** factory_vtable = *reinterpret_cast<void***>(factory.Get());
    struct RenderHook { void* target; void* detour; void** original; };
    const RenderHook hooks[] = {
        {factory_vtable[10], reinterpret_cast<void*>(&hook_create_swap_chain), reinterpret_cast<void**>(&original_create_swap_chain)},
        {factory_vtable[15], reinterpret_cast<void*>(&hook_create_swap_chain_for_hwnd), reinterpret_cast<void**>(&original_create_swap_chain_for_hwnd)},
        {swap_vtable[8], reinterpret_cast<void*>(&hook_present), reinterpret_cast<void**>(&original_present)},
        {swap_vtable[22], reinterpret_cast<void*>(&hook_present1), reinterpret_cast<void**>(&original_present1)},
        {swap_vtable[13], reinterpret_cast<void*>(&hook_resize_buffers), reinterpret_cast<void**>(&original_resize_buffers)},
        {swap_vtable[39], reinterpret_cast<void*>(&hook_resize_buffers1), reinterpret_cast<void**>(&original_resize_buffers1)},
    };
    size_t installed = 0;
    for (const auto& hook : hooks) {
        if (MH_CreateHook(hook.target, hook.detour, hook.original) != MH_OK) break;
        ++installed;
    }
    if (installed == std::size(hooks)) {
        for (const auto& hook : hooks) MH_QueueEnableHook(hook.target);
        if (MH_ApplyQueued() == MH_OK) return true;
    }

    render_disabled = true;
    for (size_t i = 0; i < installed; ++i) MH_QueueDisableHook(hooks[i].target);
    MH_ApplyQueued();
    return false;
}

// ---------------------------------------------------------------------------
// The external renderer drives the mods on the SDK thread and draws into a layered window.
// It is the packaged default and is also used when the game's present queue cannot be verified.
// ---------------------------------------------------------------------------

struct ExternalCommand {
    bool text = false;
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float size = 0.0f;
    uint32_t color = 0;
    std::wstring string;
};

constexpr COLORREF external_key = RGB(0, 0, 1); // drawn as nothing
constexpr uint32_t external_key_pixel = 1;      // the same as a BGRX pixel

std::vector<ExternalCommand> external_commands;
HDC external_dc = nullptr;
std::vector<std::pair<int, HFONT>> external_fonts;
bool external_repaint = false;
bool interactive_overlay=false;
bool overlay_click=false;
POINT click_screen{};
int overlay_wheel=0;

HFONT external_font(float size) {
    const int height = std::max(8, static_cast<int>(std::lround(size)));
    for (const auto& [known, font] : external_fonts) {
        if (known == height) {
            return font;
        }
    }
    HFONT font = CreateFontW(-height, 0, 0, 0, height >= 26 ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, height >= 26 ? L"Bahnschrift" : L"Segoe UI");
    external_fonts.emplace_back(height, font);
    return font;
}

std::wstring external_widen(const char* utf8) {
    const int length = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (length <= 1) {
        return {};
    }
    std::wstring wide(static_cast<size_t>(length - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wide.data(), length);
    return wide;
}

void VICTORY_MOD_CALL external_draw_text(float x, float y, float size, uint32_t color, const char* text) {
    if (!text || !*text) {
        return;
    }
    ExternalCommand command;
    command.text = true;
    command.x = x;
    command.y = y;
    command.size = size;
    command.color = color;
    command.string = external_widen(text);
    external_commands.push_back(std::move(command));
}

void VICTORY_MOD_CALL external_draw_rect(float x, float y, float width, float height, uint32_t color) {
    if (width <= 0.0f || height <= 0.0f) {
        return;
    }
    ExternalCommand command;
    command.x = x;
    command.y = y;
    command.width = width;
    command.height = height;
    command.color = color;
    external_commands.push_back(std::move(command));
}

SIZE external_text_size(float size, const std::wstring& text) {
    SIZE extent{};
    if (external_dc && !text.empty()) {
        SelectObject(external_dc, external_font(size));
        GetTextExtentPoint32W(external_dc, text.c_str(), static_cast<int>(text.size()), &extent);
    }
    return extent;
}

void VICTORY_MOD_CALL external_measure_text(float size, const char* text, float* width, float* height) {
    SIZE extent{};
    if (text) {
        extent = external_text_size(size, external_widen(text));
    }
    if (width) {
        *width = static_cast<float>(extent.cx);
    }
    if (height) {
        *height = static_cast<float>(extent.cy);
    }
}

LRESULT CALLBACK external_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        BeginPaint(window, &paint);
        EndPaint(window, &paint);
        external_repaint = true;
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_SETCURSOR:
        if (interactive_overlay) {
            SetCursor(LoadCursor(nullptr, IDC_ARROW));
            return TRUE;
        }
        return DefWindowProcW(window,message,wparam,lparam);
    case WM_LBUTTONDOWN:
        click_screen={static_cast<short>(LOWORD(lparam)),static_cast<short>(HIWORD(lparam))};
        overlay_click=interactive_overlay && ClientToScreen(window,&click_screen);
        return 0;
    case WM_MOUSEWHEEL:
        if (interactive_overlay) overlay_wheel+=GET_WHEEL_DELTA_WPARAM(wparam);
        return 0;
    case WM_APP + 2:
        if (interactive_overlay && wparam < focus_key_presses.size())
            focus_key_presses[wparam]=1;
        return 0;
    case WM_NCHITTEST:
        return interactive_overlay ? HTCLIENT : HTTRANSPARENT;
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}

struct ExternalSearch {
    HWND ours = nullptr;
    HWND best = nullptr;
    int64_t best_area = 0;
};

int64_t title_window_area(HWND window, HWND ours) {
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    if (process != GetCurrentProcessId() || window == ours || !IsWindowVisible(window) || IsIconic(window) ||
        GetAncestor(window, GA_ROOT) != window || GetWindow(window, GW_OWNER)) return 0;
    RECT client{};
    if (!GetClientRect(window, &client)) return 0;
    const int64_t area = static_cast<int64_t>(client.right - client.left) * (client.bottom - client.top);
    return area >= 320 * 200 ? area : 0;
}

BOOL CALLBACK external_enum(HWND window, LPARAM lparam) {
    auto* search = reinterpret_cast<ExternalSearch*>(lparam);
    const int64_t area = title_window_area(window, search->ours);
    if (area > search->best_area) {
        search->best_area = area;
        search->best = window;
    }
    return TRUE;
}

HWND external_title_window(HWND ours, HWND foreground) {
    if (title_window_area(foreground, ours)) return foreground;
    ExternalSearch search;
    search.ours = ours;
    EnumWindows(external_enum, reinterpret_cast<LPARAM>(&search));
    return search.best;
}

struct ExternalSurface {
    HBITMAP bitmap = nullptr;
    uint32_t* pixels = nullptr;
    int width = 0;
    int height = 0;
};

bool external_surface_fit(ExternalSurface* surface, int width, int height) {
    if (surface->bitmap && surface->width == width && surface->height == height) {
        return true;
    }
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height; // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(external_dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) {
        return false;
    }
    SelectObject(external_dc, bitmap);
    if (surface->bitmap) {
        DeleteObject(surface->bitmap);
    }
    surface->bitmap = bitmap;
    surface->pixels = static_cast<uint32_t*>(bits);
    surface->width = width;
    surface->height = height;
    return true;
}

// What the commands cover, clipped to the surface. Empty when they draw nothing in it.
RECT external_bounds(const ExternalSurface& surface) {
    RECT bounds{surface.width, surface.height, 0, 0};
    for (const auto& command : external_commands) {
        RECT box{};
        box.left = static_cast<LONG>(std::floor(command.x));
        box.top = static_cast<LONG>(std::floor(command.y));
        if (command.text) {
            const SIZE extent = external_text_size(command.size, command.string);
            box.right = box.left + extent.cx + 2;
            box.bottom = box.top + extent.cy + 2;
        } else {
            box.right = static_cast<LONG>(std::ceil(command.x + command.width));
            box.bottom = static_cast<LONG>(std::ceil(command.y + command.height));
        }
        bounds.left = std::min(bounds.left, box.left);
        bounds.top = std::min(bounds.top, box.top);
        bounds.right = std::max(bounds.right, box.right);
        bounds.bottom = std::max(bounds.bottom, box.bottom);
    }
    bounds.left = std::clamp<LONG>(bounds.left, 0, surface.width);
    bounds.top = std::clamp<LONG>(bounds.top, 0, surface.height);
    bounds.right = std::clamp<LONG>(bounds.right, 0, surface.width);
    bounds.bottom = std::clamp<LONG>(bounds.bottom, 0, surface.height);
    return bounds;
}

uint64_t external_hash() {
    uint64_t hash = 1469598103934665603ULL;
    const auto mix = [&hash](const void* data, size_t size) {
        const auto* bytes = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < size; ++i) {
            hash = (hash ^ bytes[i]) * 1099511628211ULL;
        }
    };
    for (const auto& command : external_commands) {
        mix(&command.text, sizeof(command.text));
        mix(&command.x, sizeof(float) * 5);
        mix(&command.color, sizeof(command.color));
        mix(command.string.data(), command.string.size() * sizeof(wchar_t));
    }
    return hash;
}

void external_render(const ExternalSurface& surface, const RECT& bounds) {
    GdiFlush();
    for (LONG y = bounds.top; y < bounds.bottom; ++y) {
        uint32_t* row = surface.pixels + static_cast<size_t>(y) * surface.width;
        std::fill(row + bounds.left, row + bounds.right, external_key_pixel);
    }
    SetBkMode(external_dc, TRANSPARENT);
    for (const auto& command : external_commands) {
        const uint32_t red = (command.color >> 24) & 0xff;
        const uint32_t green = (command.color >> 16) & 0xff;
        const uint32_t blue = (command.color >> 8) & 0xff;
        const uint32_t alpha = command.color & 0xff;
        if (command.text) {
            if (alpha < 24) {
                continue;
            }
            SelectObject(external_dc, external_font(command.size));
            SetTextColor(external_dc, RGB(red, green, blue));
            TextOutW(external_dc, static_cast<int>(std::lround(command.x)), static_cast<int>(std::lround(command.y)),
                command.string.c_str(), static_cast<int>(command.string.size()));
            continue;
        }
        if (alpha == 0) {
            continue;
        }
        GdiFlush();
        const LONG left = std::clamp<LONG>(static_cast<LONG>(std::floor(command.x)), 0, surface.width);
        const LONG top = std::clamp<LONG>(static_cast<LONG>(std::floor(command.y)), 0, surface.height);
        const LONG right = std::clamp<LONG>(static_cast<LONG>(std::ceil(command.x + command.width)), 0, surface.width);
        const LONG bottom = std::clamp<LONG>(static_cast<LONG>(std::ceil(command.y + command.height)), 0, surface.height);
        for (LONG y = top; y < bottom; ++y) {
            uint32_t* row = surface.pixels + static_cast<size_t>(y) * surface.width;
            for (LONG x = left; x < right; ++x) {
                uint32_t pixel = 0;
                if (row[x] == external_key_pixel) {
                    pixel = blue | (green << 8) | (red << 16);
                } else {
                    const uint32_t under = row[x];
                    const uint32_t b = (blue * alpha + (under & 0xff) * (255 - alpha)) / 255;
                    const uint32_t g = (green * alpha + ((under >> 8) & 0xff) * (255 - alpha)) / 255;
                    const uint32_t r = (red * alpha + ((under >> 16) & 0xff) * (255 - alpha)) / 255;
                    pixel = b | (g << 8) | (r << 16);
                }
                if (pixel == external_key_pixel) {
                    pixel = 0; // black, not the key
                }
                row[x] = pixel;
            }
        }
    }
    GdiFlush();
}

void run_external_window() {
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = external_window_proc;
    window_class.hInstance = host_module;
    window_class.lpszClassName = L"Gta6ModSdkExternalWindow";
    RegisterClassExW(&window_class);
    HWND window = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        window_class.lpszClassName, L"gta6-mod-sdk", WS_POPUP, 0, 0, 16, 16, nullptr, nullptr, host_module, nullptr);
    external_dc = CreateCompatibleDC(nullptr);
    if (!window || !external_dc) {
        sdk_log(VICTORY_MOD_LOG_ERROR, "External window could not be created");
        return;
    }
    SetLayeredWindowAttributes(window, external_key, 0, LWA_COLORKEY);
    sdk_log(VICTORY_MOD_LOG_INFO, "External window mode: the menu is drawn in a window of its own");

    const auto helper_path = sdk_directory() / L"menu_focus.exe";
    const auto parent_id = std::to_wstring(GetCurrentProcessId());
    const auto caption = L"Darner menu input " + parent_id;
    bool focus_helper_started = false;
    HWND focus_window = nullptr;
    ExternalSurface surface;
    HWND title = nullptr;
    bool shown = false;
    uint64_t last_hash = 0;
    RECT last_place{};
    int last_title_width = 0;
    int last_title_height = 0;
    auto last_frame = std::chrono::steady_clock::now();
    auto last_search = last_frame - std::chrono::seconds(10);
    auto title_settled_at = last_frame;
    bool announced = false;
    bool was_active = false;
    bool primary_was_down = false;
    bool polled_press = false;

    while (!stopping) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }

        const auto now = std::chrono::steady_clock::now();
        const HWND foreground = GetForegroundWindow();
        const HWND previous_title = title;
        if (foreground != title && title_window_area(foreground, window)) {
            title = foreground;
        } else if (now - last_search >= std::chrono::seconds(1)) {
            last_search = now;
            title = external_title_window(window, foreground);
        }
        if (title && !announced) {
            announced = true;
            sdk_log(VICTORY_MOD_LOG_INFO, "External window: found the title's window");
        }
        const bool changed_title = title != previous_title;

        RECT client{};
        POINT origin{0, 0};
        const bool have_title = title && IsWindowVisible(title) && !IsIconic(title) && GetClientRect(title, &client) &&
            ClientToScreen(title, &origin);
        const int width = have_title ? client.right - client.left : 0;
        const int height = have_title ? client.bottom - client.top : 0;
        if (changed_title || width != last_title_width || height != last_title_height) {
            last_title_width = width;
            last_title_height = height;
            title_settled_at = now;
        }
        if (menu::is_open() && !focus_helper_started) {
            focus_helper_started = true;
            std::wstring command = L"\"" + helper_path.wstring() + L"\" " + parent_id;
            STARTUPINFOW startup{sizeof(startup)};
            startup.dwFlags = STARTF_USESHOWWINDOW;
            startup.wShowWindow = SW_HIDE;
            PROCESS_INFORMATION helper{};
            if (CreateProcessW(helper_path.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                nullptr, nullptr, &startup, &helper)) {
                CloseHandle(helper.hThread);
                CloseHandle(helper.hProcess);
            }
        }
        if (!focus_window && focus_helper_started) focus_window = FindWindowW(L"STATIC", caption.c_str());
        const bool active = have_title && width > 0 && height > 0 && (foreground == title || foreground == window || (focus_window && foreground == focus_window));

        const float delta = std::clamp(std::chrono::duration<float>(now - last_frame).count(), 1.0f / 240.0f, 0.1f);
        last_frame = now;
        if (active) {
            poll_keys();
            if (!was_active || changed_title) previous_keys = current_keys;
        } else {
            previous_keys = current_keys;
            current_keys.fill(0); // keys typed into other windows are not ours
        }

        const int primary_button=GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
        const bool primary_down=(GetAsyncKeyState(primary_button) & 0x8000)!=0;
        // Windows sends mouse messages only for the visible pixels of a color-keyed window.
        // Poll the button for the rest of the panel and deduplicate a late window message.
        const bool window_click = overlay_click && !polled_press;
        const bool passthrough_click = (active || was_active) && primary_down && !primary_was_down;
        if (!primary_down || changed_title) polled_press = false;
        else if (passthrough_click && !window_click) polled_press = true;
        was_active=active;
        primary_was_down=primary_down;
        if (!active || changed_title || !focus_window || foreground!=focus_window) focus_key_presses.fill(0);
        POINT cursor = click_screen;
        const bool have_cursor = window_click || GetCursorPos(&cursor)!=FALSE;
        const int ticks = active && !changed_title ? overlay_wheel/WHEEL_DELTA : 0;
        overlay_wheel%=WHEEL_DELTA;
        if (!active || changed_title) overlay_wheel = 0;
        if (!changed_title && have_cursor && (active || (have_title && passthrough_click)))
            menu::pointer_input(float(cursor.x-origin.x),float(cursor.y-origin.y),
                (active && window_click) || passthrough_click,ticks,active && primary_down,!active);
        else menu::pointer_input(-1,-1,false,0);
        overlay_click=false;
        external_commands.clear();
        const victory_mod_frame frame = {
            sizeof(victory_mod_frame),
            static_cast<uint32_t>(std::max(width, 0)),
            static_cast<uint32_t>(std::max(height, 0)),
            delta,
            external_draw_text,
            external_measure_text,
            frame_key_down,
            frame_key_pressed,
            external_draw_rect,
        };
        {
            std::scoped_lock lock(overlay_mutex); // nothing else takes it in this mode; run_frame expects it
            frame_input_window = active ? foreground : nullptr;
            run_frame(frame);
        }
        focus_key_presses.fill(0);

        const bool interactive=active && menu::is_open();
        const int transparency=interactive ? menu::transparency_percent() : 0;
        const BYTE desired_alpha=(transparency > 0 && transparency < 100)
            ? static_cast<BYTE>(std::clamp(255 - transparency * 230 / 100, 25, 255))
            : 255;
        static BYTE current_alpha = 255;
        if (desired_alpha != current_alpha) {
            current_alpha = desired_alpha;
            SetLayeredWindowAttributes(window, external_key, current_alpha,
                current_alpha == 255 ? LWA_COLORKEY : (LWA_COLORKEY | LWA_ALPHA));
        }
        if(interactive!=interactive_overlay) {
            interactive_overlay=interactive;
            auto style=GetWindowLongPtrW(window,GWL_EXSTYLE);
            SetWindowLongPtrW(window,GWL_EXSTYLE,interactive ? style & ~WS_EX_TRANSPARENT : style | WS_EX_TRANSPARENT);
            overlay_wheel=0;
        }
        if (active && focus_window && menu::is_open() && foreground == title) {
            ShowWindowAsync(focus_window, SW_SHOWNOACTIVATE);
            SetForegroundWindow(focus_window);
        } else if (active && !menu::is_open() && foreground == focus_window) {
            PostMessageW(focus_window, WM_APP + 1, reinterpret_cast<WPARAM>(title), 0);
        }
        RECT bounds{};
        const bool startup_settled = menu::is_open() || (have_title && now - title_settled_at >= std::chrono::milliseconds(2500));
        const bool drawable = active && startup_settled && !external_commands.empty() && external_surface_fit(&surface, width, height);
        if (drawable) {
            bounds = external_bounds(surface);
        }
        if (!drawable || bounds.right <= bounds.left || bounds.bottom <= bounds.top) {
            if (shown) {
                ShowWindow(window, SW_HIDE);
                shown = false;
                last_hash = 0;
            }
        } else {
            const RECT place{origin.x + bounds.left, origin.y + bounds.top, origin.x + bounds.right, origin.y + bounds.bottom};
            const uint64_t hash = external_hash();
            const bool moved = !EqualRect(&place, &last_place);
            if (hash != last_hash || moved || !shown || external_repaint) {
                external_repaint = false;
                external_render(surface, bounds);
                SetWindowPos(window, HWND_TOPMOST, place.left, place.top, place.right - place.left, place.bottom - place.top,
                    SWP_NOACTIVATE);
                if (HDC target = GetDC(window)) {
                    BitBlt(target, 0, 0, place.right - place.left, place.bottom - place.top, external_dc, bounds.left,
                        bounds.top, SRCCOPY);
                    ReleaseDC(window, target);
                }
                if (!shown) ShowWindow(window, SW_SHOWNOACTIVATE);
                shown = true;
                last_hash = hash;
                last_place = place;
            }
        }
        flush_trace();
        std::this_thread::sleep_for(std::chrono::milliseconds(active ? 16 : 100));
    }
    DestroyWindow(window);
}

bool external_window_wanted() {
    std::error_code error;
    return std::filesystem::exists(sdk_directory() / L"external-window.txt", error);
}

void monitor_render_window() {
    using Clock = std::chrono::steady_clock;
    auto watched_since = Clock::now();
    while (!stopping && !render_disabled) {
        const HWND foreground = GetForegroundWindow();
        const HWND title = title_window_area(foreground, nullptr) ? foreground : nullptr;
        const auto now = Clock::now();
        {
            std::scoped_lock lock(overlay_mutex);
            if (render_title != title) {
                render_title = title;
                watched_since = now;
                if (overlay) {
                    overlay->clear_focus();
                    if ((title && overlay->window() != title) || !IsWindowVisible(overlay->window())) retire_overlay();
                }
                previous_keys.fill(0);
                current_keys.fill(0);
                menu::pointer_input(-1, -1, false, 0);
            }
            if (title && now - std::max(watched_since, last_rendered) >= std::chrono::seconds(3)) break;
        }
        flush_trace();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    render_disabled = true;
    std::scoped_lock lock(overlay_mutex);
    render_title = nullptr;
    retire_overlay();
}

DWORD WINAPI start(LPVOID) {
    sdk_log(VICTORY_MOD_LOG_INFO, "Victory Mod SDK host starting");
    host::trace("event=session_start trainer_version=" TRAINER_VERSION);
    const MH_STATUS initialized = MH_Initialize();
    if (initialized != MH_OK && initialized != MH_ERROR_ALREADY_INITIALIZED) {
        sdk_log(VICTORY_MOD_LOG_ERROR, "Could not initialize MinHook");
        return 1;
    }
    const bool external_requested = external_window_wanted();
    const bool render_hooks_installed = !external_requested && install_render_hooks();
    updater.configure(sdk_directory(),host_module);
    menu::configure_updates(TRAINER_VERSION,[]{updater.start(true);});
    load_mods();
    sdk_log(VICTORY_MOD_LOG_INFO, "Victory Mod SDK host ready");
    if (render_hooks_installed) monitor_render_window();
    if (!stopping) {
        if (!external_requested) sdk_log(VICTORY_MOD_LOG_INFO, "Verified D3D12 presentation unavailable; using external window");
        run_external_window();
    }
    flush_trace(true);
    return 0;
}

} // namespace

namespace host {

void log(victory_mod_log_level level, const char* message) {
    sdk_log(level, message);
}

void trace(std::string_view message) {
    SYSTEMTIME time{};
    GetLocalTime(&time);
    char timestamp[60]{};
    std::snprintf(timestamp,sizeof(timestamp),"%04u-%02u-%02u %02u:%02u:%02u.%03u pid=%lu ",
        time.wYear,time.wMonth,time.wDay,time.wHour,time.wMinute,time.wSecond,time.wMilliseconds,GetCurrentProcessId());
    std::scoped_lock lock(trace_mutex);
    if (trace_buffer.size()+message.size()+sizeof(timestamp)>512*1024) {
        ++trace_dropped;
        return;
    }
    trace_buffer+=timestamp;
    for (const char ch : message) trace_buffer+=ch=='\r' || ch=='\n' ? ' ' : ch;
    trace_buffer+="\r\n";
}

uintptr_t title_base() {
    return sdk_title_base();
}

size_t title_size() {
    return sdk_title_size();
}

bool read_memory(uintptr_t address, void* output, size_t size) {
    return sdk_read_memory(address, output, size) != 0;
}

bool write_memory(uintptr_t address, const void* data, size_t size) {
    return sdk_write_memory(address, data, size) != 0;
}

bool install_hook(void* target, void* detour, void** original) {
    // The SDK's own hooks belong to no mod: they stay when a mod is reloaded.
    return install_detour(target, detour, original);
}

void fault_mod(void* owner) noexcept {
    for (auto& mod : mods) {
        if (mod.module == owner) {
            disable_mod(mod);
            return;
        }
    }
}

void enter_mod(void* owner) {
    for (auto& mod : mods) {
        if (mod.module == owner) {
            hook_sink = &mod.hooks;
            menu::set_current(owner, mod.descriptor ? mod.descriptor->name : nullptr);
            return;
        }
    }
}

void leave_mod() {
    hook_sink = nullptr;
    menu::set_current(nullptr, nullptr);
}

} // namespace host

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        host_module = instance;
        DisableThreadLibraryCalls(instance);
        if (HANDLE thread = CreateThread(nullptr, 0, start, nullptr, 0, nullptr)) {
            CloseHandle(thread);
        }
    } else if (reason == DLL_PROCESS_DETACH) {
        stopping = true;
    }
    return TRUE;
}
