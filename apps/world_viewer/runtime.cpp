#include "runtime.hpp"

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <filesystem>
#include <stdexcept>

namespace {
void check_dx12() {
    using Microsoft::WRL::ComPtr;
    const auto lib = LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto create = lib ? reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(
        GetProcAddress(lib, "D3D12CreateDevice")) : nullptr;
    if (!create) throw std::runtime_error("DirectX 12 unavailable (d3d12.dll)");

    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
        throw std::runtime_error("Cannot initialize DXGI");
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT i = 0; SUCCEEDED(factory->EnumAdapters1(i, &adapter)); ++i) {
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(adapter->GetDesc1(&desc)) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
        ComPtr<ID3D12Device> device;
        if (FAILED(create(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) continue;
        D3D12_FEATURE_DATA_SHADER_MODEL model{D3D_SHADER_MODEL_6_0};
        if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model)))
            && model.HighestShaderModel >= D3D_SHADER_MODEL_6_0) return;
    }
    throw std::runtime_error("No DirectX 12 hardware adapter with Shader Model 6.0");
}
} // namespace

void verify_runtime() {
    namespace fs = std::filesystem;
    struct File { const char* name; std::uintmax_t bytes; };
    static constexpr File files[] = {
#include "runtime_files.inc"
    };
    for (const auto& file : files) {
        if (!fs::is_regular_file(file.name) || (file.bytes && fs::file_size(file.name) != file.bytes))
            throw std::runtime_error(std::string("Missing or incomplete runtime file: ") + file.name);
    }
    if (!LoadLibraryExW(fs::absolute("world.dll").c_str(), nullptr,
                        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32))
        throw std::runtime_error("Cannot load world.dll, Windows error " + std::to_string(GetLastError()));
    check_dx12();
}

void show_error_box(const char* utf8_message, const wchar_t* title) {
    if (!utf8_message) utf8_message = "Unknown error";
    const int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8_message, -1, nullptr, 0);
    if (needed > 0) {
        std::wstring wide(static_cast<size_t>(needed - 1), L'\0');
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8_message, -1, wide.data(), needed) > 0) {
            MessageBoxW(nullptr, wide.c_str(), title, MB_OK | MB_ICONERROR);
            return;
        }
    }
    MessageBoxA(nullptr, utf8_message, "Genesis | Startup or runtime error", MB_OK | MB_ICONERROR);
}
