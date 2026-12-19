#pragma once
#include "d3d9_device_fixture.hpp"
#include <wrl/client.h>
#include <cstdio>
#include <cstring>
#include <functional>
#include <stdexcept>
namespace {
// Explicit test profile only: the ordinary D3D9 path remains the default.
// The original code still evaluates and draws independently. Only resource
// allocation is adapted for Ex; managed-pool eviction/reset is not qualified.
struct NativeApi {
    HMODULE module = nullptr;
    Microsoft::WRL::ComPtr<IDirect3D9> api;
    NativeApi() {
        char profile[8]{};
        const auto size = GetEnvironmentVariableA("MDS_TEST_DX9EX", profile, sizeof profile);
        if (!size)
            return;
        if (size >= sizeof profile || std::strcmp(profile, "1"))
            throw std::runtime_error("MDS_TEST_DX9EX must be 1");
        module = LoadLibraryExW(L"d3d9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module)
            throw std::runtime_error("system D3D9 runtime");
        using Create = HRESULT(WINAPI*)(UINT, IDirect3D9Ex**);
        const auto create = reinterpret_cast<Create>(GetProcAddress(module, "Direct3DCreate9Ex"));

        IDirect3D9Ex* created = nullptr;
        if (!create || FAILED(create(D3D_SDK_VERSION, &created))) {
            FreeLibrary(module);
            throw std::runtime_error("Direct3DCreate9Ex failed");
        }
        api.Attach(created);
        std::puts("Original GPU oracle profile: D3D9Ex HAL (explicit, managed allocation adapter)");
    }
    ~NativeApi() {
        // Keep the DLL resident until all owned API/device interfaces are released.
        api.Reset();
        if (module)
            FreeLibrary(module);
    }
};
struct ExPoolDevice : SnapshotDeviceFixture {
    using SnapshotDeviceFixture::SnapshotDeviceFixture;
    std::function<void(D3DPRIMITIVETYPE, UINT)> afterDraw;
    HRESULT STDMETHODCALLTYPE DrawPrimitive(D3DPRIMITIVETYPE type, UINT first,
                                            UINT count) override {
        const auto result = real->DrawPrimitive(type, first, count);
        if (SUCCEEDED(result) && afterDraw)
            afterDraw(type, count);
        return result;
    }
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT base, UINT minimum,
                                                   UINT vertices, UINT first, UINT count) override {
        const auto result = real->DrawIndexedPrimitive(type, base, minimum, vertices, first, count);
        if (SUCCEEDED(result) && afterDraw)
            afterDraw(type, count);
        return result;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** output) override {
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IDirect3DDevice9)) {
            *output = this;
            AddRef();
            return S_OK;
        }
        if (iid == __uuidof(IDirect3DDevice9Ex)) {
            *output = nullptr;
            return E_NOINTERFACE;
        }
        return real->QueryInterface(iid, output);
    }
    HRESULT STDMETHODCALLTYPE CreateTexture(UINT width, UINT height, UINT levels, DWORD usage,
                                            D3DFORMAT format, D3DPOOL pool,
                                            IDirect3DTexture9** texture, HANDLE* shared) override {
        if (pool == D3DPOOL_MANAGED) {
            pool = D3DPOOL_DEFAULT;
            usage |= D3DUSAGE_DYNAMIC;
        }
        return real->CreateTexture(width, height, levels, usage, format, pool, texture, shared);
    }
    HRESULT STDMETHODCALLTYPE CreateVertexBuffer(UINT length, DWORD usage, DWORD fvf, D3DPOOL pool,
                                                 IDirect3DVertexBuffer9** buffer,
                                                 HANDLE* shared) override {
        return real->CreateVertexBuffer(
            length, usage, fvf, pool == D3DPOOL_MANAGED ? D3DPOOL_DEFAULT : pool, buffer, shared);
    }
    HRESULT STDMETHODCALLTYPE CreateIndexBuffer(UINT length, DWORD usage, D3DFORMAT format,
                                                D3DPOOL pool, IDirect3DIndexBuffer9** buffer,
                                                HANDLE* shared) override {
        return real->CreateIndexBuffer(length, usage, format,
                                       pool == D3DPOOL_MANAGED ? D3DPOOL_DEFAULT : pool, buffer,
                                       shared);
    }
};
}
