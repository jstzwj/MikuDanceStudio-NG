#pragma once
#include "ray_pixel_trace.hpp"
#include "mikudancestudio/rhi_d3d9_mip_capture.hpp"

namespace {
struct RayDialogGuard {
    static inline unsigned blocked = 0;
    HHOOK hook;
    static LRESULT CALLBACK BeforeWindow(int code, WPARAM window, LPARAM data) {
        wchar_t name[32]{};
        if (code == HCBT_CREATEWND && GetClassNameW(reinterpret_cast<HWND>(window), name, 32) &&
            !std::wcscmp(name, L"#32770")) {
            ++blocked;
            std::fputs("Native Ray dialog blocked before display\n", stderr);
            return 1;
        }
        return CallNextHookEx(nullptr, code, window, data);
    }
    RayDialogGuard()
        : hook(SetWindowsHookExW(WH_CBT, BeforeWindow, nullptr, GetCurrentThreadId())) {
        Check(hook != nullptr, "native Ray dialog guard");
    }
    ~RayDialogGuard() { UnhookWindowsHookEx(hook); }
};

// Keep the light MRT alive through the root's fullscreen passes. Identify the
// point-light draw by the complete three-target HDR/additive contract.
struct RayLightObserver : SnapshotDeviceFixture {
    using SnapshotDeviceFixture::SnapshotDeviceFixture;
    Com<IDirect3DSurface9> specular;
    std::function<bool()> drawingLamp;
    std::ofstream samples;
    std::ofstream materials;
    std::filesystem::path traceDirectory;
    bool sweepMask = false;
    std::function<int()> subset;
    void TraceTexture(UINT start, UINT count) {
        // A user-selected model draw has two material MRT passes. Capture
        // the bound albedo once, without regenerating the original's mips.
        const auto* requested = std::getenv("MDS_RAY_TEXTURE_SUBSET");
        if (!requested || capturedTexture || std::to_string(subset()) != requested)
            return;
        Com<IDirect3DBaseTexture9> bound;
        Hr(real->GetTexture(0, bound.Out()), "Ray material sampler 0");
        Check(bound.p && bound.p->GetType() == D3DRTYPE_TEXTURE, "expected Ray albedo texture");
        auto* albedo = static_cast<IDirect3DTexture9*>(bound.p);
        Com<IDirect3DDevice9> owner;
        Hr(albedo->GetDevice(owner.Out()), "Ray texture owner");
        D3DSURFACE_DESC desc{};
        Hr(albedo->GetLevelDesc(0, &desc), "Ray texture description");
        std::ofstream report(traceDirectory / "texture-levels.txt");
        report << "subset " << subset() << " firstIndex " << start << " triangles " << count
               << " base " << desc.Width << ' ' << desc.Height << " format " << desc.Format
               << " usage " << desc.Usage << " levels " << albedo->GetLevelCount() << std::endl;
        mikudancestudio::rhi::ModelTextureData levels;
        Hr(mikudancestudio::rhi::CaptureD3D9GeneratedMips(owner.p, albedo, true, levels),
           "read original Ray material mips");
        for (unsigned i = 0; i < levels.levels.size(); ++i) {
            const auto& image = levels.levels[i];
            report << i << ' ' << image.width << ' ' << image.height << '\n';
            SaveRenderBytes(traceDirectory, "albedo-" + std::to_string(i) + ".rgba",
                            image.pixels.data(), image.pixels.size());
        }
        report.close();
        Check(bool(report), "write native Ray texture levels");
        capturedTexture = true;
    }
    bool capturedTexture = false;
    void TraceSurface(std::ostream& out, IDirect3DSurface9* surface,
                      ray_scene::TraceAttachment trace = {}) {
        D3DSURFACE_DESC desc{};
        Hr(surface->GetDesc(&desc), "trace surface description");
        Com<IDirect3DSurface9> staging;
        Com<IDirect3DTexture9> system;
        Hr(real->CreateTexture(desc.Width, desc.Height, 1, 0, desc.Format, D3DPOOL_SYSTEMMEM,
                               system.Out(), nullptr),
           "trace staging");
        Hr(system->GetSurfaceLevel(0, staging.Out()), "trace staging surface");
        Hr(real->GetRenderTargetData(surface, staging.p), "trace readback");
        D3DLOCKED_RECT lock{};
        Hr(staging->LockRect(&lock, nullptr, D3DLOCK_READONLY), "trace lock");
        out << ' ' << desc.Width << 'x' << desc.Height << " fmt=" << unsigned(desc.Format);
        ray_scene::TracePixels(out, static_cast<const unsigned char*>(lock.pBits), desc.Width,
                               desc.Height, MmeRecordingDevice::PixelBytes(desc.Format), lock.Pitch,
                               desc.Format == D3DFMT_A8R8G8B8 || desc.Format == D3DFMT_X8R8G8B8);
        if (trace.filename) {
            const auto expected = trace.pixelBytes == 1 ? D3DFMT_L8 : D3DFMT_A16B16G16R16F;
            Check(desc.Format == expected && desc.Width == ray_scene::width &&
                      desc.Height == ray_scene::height,
                  "unexpected Ray full-resolution attachment");
            std::ofstream raw(traceDirectory / trace.filename, std::ios::binary);
            for (unsigned y = 0; y < desc.Height; ++y)
                raw.write(static_cast<const char*>(lock.pBits) + std::ptrdiff_t(y) * lock.Pitch,
                          desc.Width * trace.pixelBytes);
            raw.close();
            Check(bool(raw), "write Ray trace attachment");
        }
        Hr(staging->UnlockRect(), "trace unlock");
        out << '\n';
    }
    unsigned fullscreen = 0;
    void TraceShadowProgram() {
        Com<IDirect3DPixelShader9> shader;
        Hr(real->GetPixelShader(shader.Out()), "read native shadow shader");
        Check(shader.p != nullptr, "missing native shadow shader");
        UINT size = 0;
        Hr(shader->GetFunction(nullptr, &size), "native shadow bytecode length");
        std::vector<unsigned char> code(size);
        Hr(shader->GetFunction(code.data(), &size), "read native shadow bytecode");
        SaveRenderBytes(traceDirectory, "shadow.ps3", code.data(), size);
        float constants[224][4]{};
        Hr(real->GetPixelShaderConstantF(0, constants[0], 224), "read native shadow constants");
        SaveRenderBytes(traceDirectory, "shadow-registers.bin", constants, sizeof(constants));
    }
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT base, UINT first,
                                                   UINT vertices, UINT start, UINT count) override {
        const auto result = real->DrawIndexedPrimitive(type, base, first, vertices, start, count);
        if (SUCCEEDED(result) && materials.is_open()) {
            Com<IDirect3DSurface9> fourth;
            if (SUCCEEDED(real->GetRenderTarget(3, fourth.Out()))) {
                TraceTexture(start, count);
                for (unsigned slot = 0; slot < 4; ++slot) {
                    Com<IDirect3DSurface9> target;
                    if (FAILED(real->GetRenderTarget(slot, target.Out())))
                        break;
                    materials << "subset=" << subset() << " indices=" << start << '+' << count
                              << " slot=" << slot;
                    TraceSurface(materials, target.p);
                }
            }
        }
        if (FAILED(result) || !drawingLamp || !drawingLamp())
            return result;
        DWORD blend = 0, src = 0, dst = 0;
        real->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
        real->GetRenderState(D3DRS_SRCBLEND, &src);
        real->GetRenderState(D3DRS_DESTBLEND, &dst);
        if (!blend || src != D3DBLEND_ONE || dst != D3DBLEND_ONE)
            return result;
        Com<IDirect3DSurface9> colors[4];
        if (real->GetRenderTarget(3, colors[3].Out()) != D3DERR_NOTFOUND)
            return result;
        for (unsigned n = 0; n < 3; ++n) {
            D3DSURFACE_DESC desc{};
            if (FAILED(real->GetRenderTarget(n, colors[n].Out())) ||
                FAILED(colors[n]->GetDesc(&desc)) || desc.Format != D3DFMT_A16B16G16R16F ||
                desc.Width != ray_scene::width || desc.Height != ray_scene::height)
                return result;
        }
        Check(!specular.p || specular.p == colors[1].p, "ambiguous DX9 point light target");
        if (materials.is_open())
            for (unsigned slot = 0; slot < 3; ++slot) {
                materials << "light slot=" << slot;
                TraceSurface(materials, colors[slot].p);
            }
        if (!specular.p)
            std::swap(specular.p, colors[1].p);
        return result;
    }
    HRESULT STDMETHODCALLTYPE DrawPrimitiveUP(D3DPRIMITIVETYPE type, UINT count, const void* data,
                                              UINT stride) override {
        const auto result = real->DrawPrimitiveUP(type, count, data, stride);
        if (SUCCEEDED(result)) {
            ++fullscreen;
            if (sweepMask && fullscreen == 1) {
                Com<IDirect3DSurface9> shadow;
                Hr(real->GetRenderTarget(0, shadow.Out()), "native sweep shadow attachment");
                std::ostringstream sample;
                TraceSurface(sample, shadow.p, ray_scene::RootTraceAttachment(1));
            }
            if (samples.is_open()) {
                if (fullscreen == 1 && std::getenv("MDS_RAY_SHADOW_PROGRAM"))
                    TraceShadowProgram();
                for (unsigned slot = 0; slot < 4; ++slot) {
                    Com<IDirect3DSurface9> surface;
                    if (FAILED(real->GetRenderTarget(slot, surface.Out())))
                        break;
                    samples << fullscreen << " slot=" << slot;
                    TraceSurface(samples, surface.p,
                                 ray_scene::RootTraceAttachment(slot == 0 ? fullscreen : 0));
                }
                Check(bool(samples), "write root trace");
            }
        }
        return result;
    }
    void SaveSpecular(const std::filesystem::path& output) {
        Check(specular.p != nullptr, "native Ray point light MRT was not drawn");
        Com<IDirect3DSurface9> staging;
        Hr(real->CreateOffscreenPlainSurface(ray_scene::width, ray_scene::height,
                                             D3DFMT_A16B16G16R16F, D3DPOOL_SYSTEMMEM, staging.Out(),
                                             nullptr),
           "specular staging");
        Hr(real->GetRenderTargetData(specular.p, staging.p), "specular readback");
        D3DLOCKED_RECT lock{};
        Hr(staging->LockRect(&lock, nullptr, D3DLOCK_READONLY), "lock specular");
        std::ofstream file(output / "light-specular.rgba16f", std::ios::binary);
        for (unsigned y = 0; y < ray_scene::height; ++y)
            file.write(static_cast<const char*>(lock.pBits) + y * lock.Pitch, ray_scene::width * 8);
        Hr(staging->UnlockRect(), "unlock specular");
        file.close();
        Check(bool(file), "write specular");
        specular.p->Release();
        specular.p = nullptr;
    }
};

void NativeRayScene(Fixture& f, OriginalModel& model, NativeAccessories& accessories,
                    NativeMmdQueries& queries, NativeMmeOracle& engine, NativeMmhOracle& mmh,
                    NativeHostDevice& device, RayLightObserver& observer,
                    const std::filesystem::path& ray, const std::filesystem::path& output) {
    auto& app = *f.app;
    auto& r = *model.renderer;
    r.renderTargetWidth = r.renderTargetHeight = ray_scene::shadowSize;
    r.screenWidth = app.RenderWidth() = ray_scene::width;
    r.screenHeight = app.RenderHeight() = ray_scene::height;
    r.aspectRatio = float(ray_scene::width) / ray_scene::height;
    app.ViewportRect() = {0, 0, ray_scene::width, ray_scene::height};
    app.ShadowMode() = app.SelfShadowMode() = 1;
    app.GroundGridEnabled() = app.GroundShadowEnabled() = 0;
    app.AccessoryRenderSplitOrder() = 0;
    const auto pose = ray_scene::CaptureView();
    app.CameraFov() = pose.fov;
    D3DADAPTER_IDENTIFIER9 adapter{};
    Hr(f.d3d->GetAdapterIdentifier(D3DADAPTER_DEFAULT, 0, &adapter), "Ray DX9 adapter");
    std::printf("dx9 adapter: %s\n", adapter.Description);
    std::printf("Ray reference view: %s\n", pose.name);
    D3DXMATRIX world, view, projection;
    D3DXMatrixIdentity(&world);
    D3DXVECTOR3 center(0, 10, 0);
    const bool sweep = std::string_view(pose.name) == "far-sweep";
    if (pose.pitch != 0 || pose.yaw != 0) {
        app.CameraPitch() = pose.pitch;
        app.CameraYaw() = pose.yaw;
        app.CameraDistance() = pose.distance;
        app.ViewOffsetX() = app.ViewOffsetY() = 0;
        std::copy(pose.lightDirection.begin(), pose.lightDirection.end(), app.LightDirection());
        // MMD orbits by transforming the world around the focus. Its device
        // view still looks down +Z and its device light uses the orbit rotation.
        D3DXMATRIX pitch, yaw, rotation, translation;
        D3DXMatrixRotationX(&pitch, pose.pitch);
        D3DXMatrixRotationY(&yaw, pose.yaw);
        D3DXMatrixMultiply(&rotation, &yaw, &pitch);
        std::memcpy(&app.ViewRotationTransform(), &rotation, sizeof rotation);
        D3DXMatrixTranslation(&translation, -center.x, -center.y, -center.z);
        D3DXMatrixMultiply(&world, &translation, &rotation);
        const D3DXVECTOR3 raw(pose.lightDirection[0], pose.lightDirection[1],
                              pose.lightDirection[2]);
        D3DXVECTOR3 rotated;
        D3DXVec3TransformNormal(&rotated, &raw, &rotation);
        app.SceneLight().Direction = {rotated.x, rotated.y, rotated.z};
        center = {0, 0, 0};
    }
    // MMD's device camera looks 80 units along +Z, even on a dolly.
    // Normalizing a vector of length |distance| changes D3DX's rounded basis.
    const auto setView = [&](float distance) {
        const D3DXVECTOR3 eye(center.x, center.y, distance), up(0, 1, 0);
        const D3DXVECTOR3 at(eye.x, eye.y, eye.z + 80.f);
        D3DXMatrixLookAtLH(&view, &eye, &at, &up);
    };
    setView(pose.distance);
    std::puts("Ray reference device view: MMD +80Z");
    D3DXMatrixPerspectiveFovLH(&projection, pose.fov * 0.01745329238474369f, r.aspectRatio, 1,
                               100000);
    struct Slots {
        MMDApp& app;
        mdl::ModelRecord* saved;
        ~Slots() {
            app.ModelSlot(0) = saved;
            app.ModelSlot(1) = app.ModelSlot(2) = nullptr;
            app.AccessorySlot(0) = nullptr;
        }
    } slots{app, app.ModelSlot(0)};
    device.enabled = true;
    device.synchronizeQueries = false;
    RenderTarget target(&device, ray_scene::width, ray_scene::height);
    r.backbufferSurface = target.color.p;
    r.depthStencilSurface = target.depth.p;
    InitRenderStates(&app);
    const auto draw = [&]() {
        app.state.renderPassCount = 1;
        OriginalRenderApp frame(app, model);
        frame.State()->modelSlots[1] = app.ModelSlot(1);
        frame.State()->modelSlots[2] = app.ModelSlot(2);
        queries.Bind(frame.State());
        struct Unbind {
            NativeMmdQueries& q;
            ~Unbind() { q.Bind(nullptr); }
        } unbind{queries};
        InitRenderStates(&app);
        Hr(device.SetTransform(D3DTS_WORLD, &world), "Ray world");
        Hr(device.SetTransform(D3DTS_VIEW, &view), "Ray view");
        Hr(device.SetTransform(D3DTS_PROJECTION, &projection), "Ray projection");
        Hr(device.SetLight(0, &app.SceneLight()), "Ray light");
        observer.fullscreen = 0;
        Hr(device.BeginScene(), "begin native Ray frame");
        Hr(device.Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL,
                        0x00ffffff, 1, 0),
           "clear native Ray frame");
        frame.Shadow(model, view, world);
        unsigned turns = 0;
        auto& repeats = frame.RemainingTurns();
        while (repeats > 0) {
            Check(++turns <= 32, "native Ray turn convergence");
            --repeats;
            frame.Frame(model, world);
        }
        Hr(device.EndScene(), "finish native Ray frame");
        return turns;
    };
    // MMD has already drawn an ordinary frame before a user can assign ray.fx.
    // Its last draw boundary initializes MME's persistent color/depth set.
    app.ModelSlot(0) = model.model.get();
    draw();
    OriginalModel sky(model.module, f, ray / ray_scene::sky);
    OriginalModel lamp(model.module, f, ray / ray_scene::lamp);
    const auto position =
        std::find_if(lamp.model->boneTable, lamp.model->boneTable + lamp.model->boneCount,
                     [](const auto& b) { return std::strcmp(b.name, "Position") == 0; });
    const auto red = std::find_if(lamp.model->morphs, lamp.model->morphs + lamp.model->morphCount,
                                  [](const auto& m) { return std::strcmp(m.name, "R+") == 0; });
    Check(position != lamp.model->boneTable + lamp.model->boneCount &&
              red != lamp.model->morphs + lamp.model->morphCount,
          "native point light controls");
    std::copy_n(ray_scene::lightPosition, 3,
                lamp.model->boneKeys[position - lamp.model->boneTable].position);
    accessories.Load(f, 0, ray / ray_scene::carrier);
    auto& carrier = *accessories.objects[0];
    carrier.parentModel = -1;
    carrier.order = 0;
    carrier.scale = carrier.opacity = 1;
    carrier.visible = 1;
    mmh.RegisterObject(&carrier.mesh, carrier.sourcePath);
    mmh.RegisterModel(*sky.model);
    mmh.RegisterModel(*lamp.model);
    // Remove borrowed native records before the fixture disposes its owned models.
    OriginalModel* models[]{&model, &sky, &lamp};
    for (unsigned i = 0; i < 3; ++i) {
        auto& m = *models[i];
        m.model->comboSelIndex = i + 1;
        m.model->comboSelIndex2 = i;
        m.model->toonFlag = 1;
        m.Pose();
        m.Skin(app, world);
        app.ModelSlot(i) = m.model.get();
    }
    app.AccessorySlot(0) = &carrier;
    draw();
    queries.Sync(app);
    const auto mapping = output / "ray.emm";
    std::ofstream file(mapping);
    file << "[Info]\nVersion=3\n[Object]\nPmd0=" << ExpGetPmdFilename(0)
         << "\nPmd1=" << ExpGetPmdFilename(1) << "\nPmd2=" << ExpGetPmdFilename(2)
         << "\nAcs0=" << ExpGetAcsFilename(0)
         << "\n[Effect]\nDefault=none\nPmd0=" << (ray / "Main" / "main.fx").string()
         << "\nPmd1=" << (ray / ray_scene::sky).replace_extension(".fx").string()
         << "\nAcs0=" << (ray / "ray.fx").string() << '\n';
    file.close();
    Check(bool(file), "write native Ray EMM");
    engine.LoadMapping(mapping, f.window);
    const auto currentObject = mmh.Export<unsigned long long(__cdecl*)()>("GetCurrentModelID");
    observer.subset = mmh.Export<int(__cdecl*)()>("GetCurrentSubsetIndex");
    observer.drawingLamp = [&] {
        return static_cast<DWORD>(currentObject()) ==
               static_cast<DWORD>(reinterpret_cast<std::uintptr_t>(lamp.model.get()));
    };
    struct StopObservation {
        RayLightObserver& observer;
        ~StopObservation() { observer.drawingLamp = {}; }
    } stop{observer};
    std::vector<DWORD> unlit;
    const std::array<std::string, 3> toggle{"off", "on", "off-again"};
    for (unsigned index = 0; index < (sweep ? ray_scene::sweepDistances.size() : toggle.size());
         ++index) {
        const auto stage = sweep ? ray_scene::SweepFrame(index) : toggle.at(index);
        const auto dir = output / stage;
        std::filesystem::create_directories(dir);
        if (sweep) {
            const float distance = -float(ray_scene::sweepDistances[index]);
            app.CameraDistance() = distance;
            setView(distance);
            queries.Sync(app);
            observer.sweepMask = std::getenv("MDS_RAY_CASCADE_MASK") != nullptr;
            observer.traceDirectory = dir;
        }
        lamp.model->morphKeys[red - lamp.model->morphs].value = sweep || stage == "on" ? 1.f : 0.f;
        lamp.Pose();
        lamp.Skin(app, world);
        r.backbufferSurface = target.color.p;
        r.depthStencilSurface = target.depth.p;
        if (ray_scene::TraceStage(stage)) {
            observer.traceDirectory = dir;
            observer.samples.open(dir / "root-samples.txt");
            observer.materials.open(dir / "material-samples.txt");
            Check(observer.samples && observer.materials, "open native trace");
        }
        const unsigned turns = draw();
        if (observer.samples.is_open())
            observer.samples.close();
        if (observer.materials.is_open()) {
            observer.materials.close();
            Check(!std::getenv("MDS_RAY_TEXTURE_SUBSET") || observer.capturedTexture,
                  "requested Ray material texture was not traced");
        }
        auto pixels = target.Pixels(dir / "final.png");
        std::vector<unsigned char> rgba;
        rgba.reserve(4 * pixels.size());
        for (auto p : pixels)
            for (int shift : {16, 8, 0, 24})
                rgba.push_back(static_cast<unsigned char>(p >> shift));
        SaveRenderBytes(dir, "final.rgba", rgba.data(), rgba.size());
        std::printf("native Ray %s: %u turns, %u screen draws\n", stage.c_str(), turns,
                    observer.fullscreen);
        Check(turns > 1 && observer.fullscreen == 31, "unexpected native Ray root pass count");
        observer.SaveSpecular(dir);
        if (sweep) {
            if (index == 0)
                unlit = pixels;
            else if (index + 1 == ray_scene::sweepDistances.size())
                Check(unlit == pixels, "native sweep returns to its starting frame");
        } else if (stage == "off")
            unlit = std::move(pixels);
        else
            Check((stage == "on") == (unlit != pixels), "native Ray light toggle response");
    }
    app.ModelSlot(0) = app.ModelSlot(1) = app.ModelSlot(2) = nullptr;
    app.AccessorySlot(0) = nullptr;
    queries.Sync(app);
    Hr(device.BeginScene(), "retire native Ray objects");
    Hr(device.EndScene(), "finish native Ray retirement");
    device.enabled = false;
    r.backbufferSurface = r.depthStencilSurface = nullptr;
}
}
