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
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using ResizeBuffersFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using ExecuteCommandListsFn = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
using D3D12CreateDeviceFn = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
using CreateDXGIFactory1Fn = HRESULT(WINAPI*)(REFIID, void**);

PresentFn original_present = nullptr;
ResizeBuffersFn original_resize_buffers = nullptr;
ExecuteCommandListsFn original_execute_command_lists = nullptr;
HMODULE host_module = nullptr;

std::mutex queue_mutex;
std::vector<ComPtr<ID3D12CommandQueue>> direct_queues;
std::mutex overlay_mutex;
std::mutex log_mutex;
std::atomic_bool stopping = false;
std::array<uint8_t, 256> current_keys{};
std::array<uint8_t, 256> previous_keys{};
std::array<uint8_t, 256> focus_key_presses{};
update_runner::Runner updater;

struct LoadedMod {
    HMODULE module = nullptr;
    const victory_mod_descriptor* descriptor = nullptr;
    bool enabled = true;
    std::filesystem::path path;
    std::filesystem::file_time_type write_time{};
    std::vector<void*> hooks; // targets installed by this mod, removed on hot reload
};

std::vector<LoadedMod> mods;
// Hooks installed while a mod callback runs are attributed to that mod (callbacks are serialized).
std::vector<void*>* hook_sink = nullptr;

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

int VICTORY_MOD_CALL sdk_install_hook(void* target, void* detour, void** original) {
    if (!target || !detour || !original) {
        return 0;
    }
    const MH_STATUS created = MH_CreateHook(target, detour, original);
    if (created != MH_OK) {
        return 0;
    }
    if (MH_EnableHook(target) != MH_OK) {
        MH_RemoveHook(target);
        return 0;
    }
    if (hook_sink) {
        hook_sink->push_back(target);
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
        return query();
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

bool load_mod(const std::filesystem::path& path, LoadedMod* out) {
    HMODULE module = LoadLibraryExW(
        path.c_str(),
        nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) {
        sdk_log(VICTORY_MOD_LOG_ERROR, ("Could not load mod: " + path.filename().string()).c_str());
        return false;
    }
    const auto query = reinterpret_cast<victory_mod_query_fn>(GetProcAddress(module, "victory_mod_query"));
    const victory_mod_descriptor* descriptor = query ? safe_query(query) : nullptr;
    if (!descriptor || descriptor->struct_size < sizeof(victory_mod_descriptor) ||
        descriptor->abi_version != VICTORY_MOD_SDK_ABI_VERSION || !descriptor->name) {
        sdk_log(VICTORY_MOD_LOG_ERROR, ("Invalid mod ABI: " + path.filename().string()).c_str());
        FreeLibrary(module);
        return false;
    }

    LoadedMod mod;
    mod.module = module;
    mod.descriptor = descriptor;
    mod.path = path;
    std::error_code error;
    mod.write_time = std::filesystem::last_write_time(path, error);
    hook_sink = &mod.hooks;
    menu::set_current(module, descriptor->name);
    const bool loaded = !descriptor->on_load || safe_on_load(descriptor->on_load);
    menu::set_current(nullptr, nullptr);
    hook_sink = nullptr;
    if (!loaded) {
        mod.enabled = false;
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

bool safe_on_unload(void(VICTORY_MOD_CALL* callback)()) {
    __try {
        callback();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// F9: unload every mod whose DLL changed on disk (rebuilt, or renamed aside and replaced), then
// load it again; new DLLs in the mods folder are loaded too. Unchanged mods (including the Go
// runtime mod, which cannot be unloaded) are left alone. Runs on the render thread with
// overlay_mutex held, so no on_frame call is in progress.
void reload_changed_mods() {
    sdk_log(VICTORY_MOD_LOG_INFO, "Hot reload requested");
    size_t reloaded = 0;
    for (auto& mod : mods) {
        std::error_code error;
        const auto now = std::filesystem::last_write_time(mod.path, error);
        if (error || now == mod.write_time) {
            continue;
        }
        const std::string name = mod.descriptor && mod.descriptor->name ? mod.descriptor->name : "?";
        if (mod.descriptor && mod.descriptor->on_unload) {
            safe_on_unload(mod.descriptor->on_unload);
        }
        menu::remove_owner(mod.module);
        for (void* target : mod.hooks) {
            MH_DisableHook(target);
            MH_RemoveHook(target);
        }
        // Let title threads that were inside the mod's detours return before its code goes away.
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        FreeLibrary(mod.module);
        LoadedMod fresh;
        if (load_mod(mod.path, &fresh)) {
            mod = std::move(fresh);
            ++reloaded;
        } else {
            mod.module = nullptr;
            mod.descriptor = nullptr;
            mod.enabled = false;
            mod.hooks.clear();
            sdk_log(VICTORY_MOD_LOG_ERROR, ("Hot reload failed for " + name).c_str());
        }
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
            mod.enabled = false;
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
    return virtual_key < current_keys.size() && current_keys[virtual_key] ? 1 : 0;
}

int VICTORY_MOD_CALL frame_key_pressed(uint32_t virtual_key) {
    return virtual_key < current_keys.size() && !previous_keys[virtual_key] &&
        (current_keys[virtual_key] || focus_key_presses[virtual_key]) ? 1 : 0;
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
        wait_for_all_frames();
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

    bool render() {
        if (!initialized_) {
            return false;
        }
        const UINT index = swap_chain_->GetCurrentBackBufferIndex();
        if (index >= frames_.size()) {
            return false;
        }
        auto& resources = frames_[index];
        if (!wait_for_frame(resources) || FAILED(resources.allocator->Reset()) ||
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
        poll_keys();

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
        if (desc.OutputWindow && GetForegroundWindow()==desc.OutputWindow && GetCursorPos(&cursor) &&
            ScreenToClient(desc.OutputWindow,&cursor) && GetClientRect(desc.OutputWindow,&client) &&
            client.right>0 && client.bottom>0) {
            menu::pointer_input(cursor.x*float(width_)/client.right,cursor.y*float(height_)/client.bottom,
                frame_key_pressed(VK_LBUTTON)!=0,0,frame_key_down(VK_LBUTTON)!=0);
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
        original_execute_command_lists(queue_.Get(), 1, lists);
        resources.fence_value = ++next_fence_value_;
        return SUCCEEDED(queue_->Signal(fence_.Get(), resources.fence_value));
    }

private:
    bool wait_for_frame(const FrameResources& frame) const {
        if (!fence_ || frame.fence_value == 0 || fence_->GetCompletedValue() >= frame.fence_value) {
            return true;
        }
        return SUCCEEDED(fence_->SetEventOnCompletion(frame.fence_value, fence_event_)) &&
            WaitForSingleObject(fence_event_, 2000) == WAIT_OBJECT_0;
    }

    void wait_for_all_frames() const {
        for (const auto& frame : frames_) {
            wait_for_frame(frame);
        }
    }

    bool initialized_ = false;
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

ComPtr<ID3D12CommandQueue> queue_for(IDXGISwapChain* swap_chain) {
    ComPtr<ID3D12Device> swap_device;
    ComPtr<IUnknown> swap_identity;
    if (FAILED(swap_chain->GetDevice(IID_PPV_ARGS(&swap_device))) || FAILED(swap_device.As(&swap_identity))) {
        return nullptr;
    }
    std::scoped_lock lock(queue_mutex);
    for (const auto& queue : direct_queues) {
        ComPtr<ID3D12Device> queue_device;
        ComPtr<IUnknown> queue_identity;
        if (SUCCEEDED(queue->GetDevice(IID_PPV_ARGS(&queue_device))) &&
            SUCCEEDED(queue_device.As(&queue_identity)) && queue_identity.Get() == swap_identity.Get()) {
            return queue;
        }
    }
    return nullptr;
}

void STDMETHODCALLTYPE hook_execute_command_lists(
    ID3D12CommandQueue* queue,
    UINT count,
    ID3D12CommandList* const* lists) {
    if (queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
        std::scoped_lock lock(queue_mutex);
        const bool known = std::ranges::any_of(direct_queues, [queue](const auto& item) {
            return item.Get() == queue;
        });
        if (!known) {
            direct_queues.emplace_back(queue);
        }
    }
    original_execute_command_lists(queue, count, lists);
}

HRESULT STDMETHODCALLTYPE hook_present(IDXGISwapChain* swap_chain, UINT sync_interval, UINT flags) {
    {
        std::scoped_lock lock(overlay_mutex);
        if (overlay && !overlay->matches(swap_chain)) {
            overlay.reset();
        }
        if (!overlay) {
            if (auto queue = queue_for(swap_chain)) {
                auto candidate = std::make_unique<Overlay>();
                if (candidate->initialize(swap_chain, queue.Get())) {
                    overlay = std::move(candidate);
                }
            }
        }
        if (overlay && !overlay->render()) {
            sdk_log(VICTORY_MOD_LOG_ERROR, "Overlay rendering failed");
            overlay.reset();
        }
    }
    return original_present(swap_chain, sync_interval, flags);
}

HRESULT STDMETHODCALLTYPE hook_resize_buffers(
    IDXGISwapChain* swap_chain,
    UINT buffer_count,
    UINT width,
    UINT height,
    DXGI_FORMAT format,
    UINT flags) {
    {
        std::scoped_lock lock(overlay_mutex);
        if (overlay && overlay->matches(swap_chain)) {
            overlay.reset();
        }
    }
    return original_resize_buffers(swap_chain, buffer_count, width, height, format, flags);
}

bool install_render_hooks() {
    HMODULE d3d12 = nullptr;
    HMODULE dxgi = nullptr;
    while (!stopping && (!(d3d12 = GetModuleHandleW(L"d3d12.dll")) || !(dxgi = GetModuleHandleW(L"dxgi.dll")))) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (stopping) {
        return false;
    }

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

    void** swap_vtable = *reinterpret_cast<void***>(swap_chain.Get());
    void** queue_vtable = *reinterpret_cast<void***>(queue.Get());
    const MH_STATUS initialized = MH_Initialize();
    if (initialized != MH_OK && initialized != MH_ERROR_ALREADY_INITIALIZED) {
        return false;
    }
    if (MH_CreateHook(swap_vtable[8], &hook_present, reinterpret_cast<void**>(&original_present)) != MH_OK ||
        MH_CreateHook(swap_vtable[13], &hook_resize_buffers, reinterpret_cast<void**>(&original_resize_buffers)) != MH_OK ||
        MH_CreateHook(queue_vtable[10], &hook_execute_command_lists, reinterpret_cast<void**>(&original_execute_command_lists)) != MH_OK ||
        MH_EnableHook(MH_ALL_HOOKS) != MH_OK) {
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// External window mode (when external-window.txt is in the SDK's folder).
//
// The overlay above draws into the title's back buffers, which frame generation's proxy swap
// chain does not allow (the device is removed). In this mode nothing of D3D12 or DXGI is hooked:
// the mods' frames run on this DLL's own thread, and what they draw goes to a click-through,
// always-on-top window of our own placed over the title's window (GDI, color-keyed). The mods
// see the same victory_mod_frame; width and height are the title window's client size.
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
    LONG best_area = 0;
};

BOOL CALLBACK external_enum(HWND window, LPARAM lparam) {
    auto* search = reinterpret_cast<ExternalSearch*>(lparam);
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    if (process != GetCurrentProcessId() || window == search->ours || !IsWindowVisible(window) ||
        GetWindow(window, GW_OWNER) != nullptr) {
        return TRUE;
    }
    RECT client{};
    if (!GetClientRect(window, &client)) {
        return TRUE;
    }
    const LONG area = (client.right - client.left) * (client.bottom - client.top);
    if (area > search->best_area) {
        search->best_area = area;
        search->best = window;
    }
    return TRUE;
}

// The title's window: this process's largest visible top-level window.
HWND external_title_window(HWND ours) {
    ExternalSearch search;
    search.ours = ours;
    EnumWindows(external_enum, reinterpret_cast<LPARAM>(&search));
    return search.best_area >= 320 * 200 ? search.best : nullptr;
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
    sdk_log(VICTORY_MOD_LOG_INFO, "External window mode: no D3D12/DXGI hooks; the menu is drawn in a window of its own");

    const auto helper_path = sdk_directory() / L"menu_focus.exe";
    const auto parent_id = std::to_wstring(GetCurrentProcessId());
    const auto caption = L"Darner menu input " + parent_id;
    std::wstring command = L"\"" + helper_path.wstring() + L"\" " + parent_id;
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION helper{};
    if (CreateProcessW(helper_path.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &helper)) {
        CloseHandle(helper.hThread);
        CloseHandle(helper.hProcess);
    }
    HWND focus_window = nullptr;
    ExternalSurface surface;
    HWND title = nullptr;
    bool shown = false;
    uint64_t last_hash = 0;
    RECT last_place{};
    auto last_frame = std::chrono::steady_clock::now();
    auto last_search = last_frame - std::chrono::seconds(10);
    bool announced = false;
    bool was_active = false;
    bool primary_was_down = false;

    while (!stopping) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }

        const auto now = std::chrono::steady_clock::now();
        if ((!title || !IsWindow(title)) && now - last_search > std::chrono::seconds(1)) {
            last_search = now;
            title = external_title_window(window);
            if (title && !announced) {
                announced = true;
                sdk_log(VICTORY_MOD_LOG_INFO, "External window: found the title's window");
            }
        }

        RECT client{};
        POINT origin{0, 0};
        const bool have_title = title && IsWindow(title) && !IsIconic(title) && GetClientRect(title, &client) &&
            ClientToScreen(title, &origin);
        const int width = have_title ? client.right - client.left : 0;
        const int height = have_title ? client.bottom - client.top : 0;
        if (!focus_window) focus_window = FindWindowW(L"STATIC", caption.c_str());
        const HWND foreground = GetForegroundWindow();
        const bool active = have_title && width > 0 && height > 0 && (foreground == title || foreground == window || (focus_window && foreground == focus_window));

        const float delta = std::clamp(std::chrono::duration<float>(now - last_frame).count(), 1.0f / 240.0f, 0.1f);
        last_frame = now;
        if (active) {
            poll_keys();
        } else {
            previous_keys = current_keys;
            current_keys.fill(0); // keys typed into other windows are not ours
        }

        const int primary_button=GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
        const bool primary_down=(GetAsyncKeyState(primary_button) & 0x8000)!=0;
        // The color-keyed area passes clicks through to the game or desktop.
        const bool passthrough_click=(active || was_active) && primary_down && !primary_was_down;
        was_active=active;
        primary_was_down=primary_down;
        if (!focus_window || foreground!=focus_window) focus_key_presses.fill(0);
        POINT cursor=click_screen;
        const bool have_cursor=overlay_click || GetCursorPos(&cursor)!=FALSE;
        const int ticks=overlay_wheel/WHEEL_DELTA;
        overlay_wheel%=WHEEL_DELTA;
        if(have_cursor && (active || (width>0 && height>0 && passthrough_click)))
            menu::pointer_input(float(cursor.x-origin.x),float(cursor.y-origin.y),
                overlay_click || passthrough_click,ticks,active && primary_down,!overlay_click);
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
        const bool drawable = active && !external_commands.empty() && external_surface_fit(&surface, width, height);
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
                    SWP_NOACTIVATE | SWP_SHOWWINDOW);
                if (HDC target = GetDC(window)) {
                    BitBlt(target, 0, 0, place.right - place.left, place.bottom - place.top, external_dc, bounds.left,
                        bounds.top, SRCCOPY);
                    ReleaseDC(window, target);
                }
                shown = true;
                last_hash = hash;
                last_place = place;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(active ? 16 : 100));
    }
    DestroyWindow(window);
}

bool external_window_wanted() {
    std::error_code error;
    return std::filesystem::exists(sdk_directory() / L"external-window.txt", error);
}

DWORD WINAPI start(LPVOID) {
    sdk_log(VICTORY_MOD_LOG_INFO, "Victory Mod SDK host starting");
    if (external_window_wanted()) {
        const MH_STATUS initialized = MH_Initialize();
        if (initialized != MH_OK && initialized != MH_ERROR_ALREADY_INITIALIZED) {
            sdk_log(VICTORY_MOD_LOG_ERROR, "Could not initialize MinHook");
            return 1;
        }
        updater.configure(sdk_directory(),host_module);
        menu::configure_updates(TRAINER_VERSION,[]{updater.start(true);});
        load_mods();
        sdk_log(VICTORY_MOD_LOG_INFO, "Victory Mod SDK host ready");
        run_external_window();
        return 0;
    }
    if (!install_render_hooks()) {
        sdk_log(VICTORY_MOD_LOG_ERROR, "Could not install D3D12/DXGI hooks");
        return 1;
    }
    {
        // The render thread walks the mods and the menu under this lock.
        std::scoped_lock lock(overlay_mutex);
        updater.configure(sdk_directory(),host_module);
        menu::configure_updates(TRAINER_VERSION,[]{updater.start(true);});
        load_mods();
    }
    sdk_log(VICTORY_MOD_LOG_INFO, "Victory Mod SDK host ready");
    return 0;
}

} // namespace

namespace host {

void log(victory_mod_log_level level, const char* message) {
    sdk_log(level, message);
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
    std::vector<void*>* const sink = hook_sink;
    hook_sink = nullptr;
    const bool installed = sdk_install_hook(target, detour, original) != 0;
    hook_sink = sink;
    return installed;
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
