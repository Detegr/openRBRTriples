#include "Dx.hpp"
#include "Globals.hpp"
#include "IPlugin.h"
#include "RBR.hpp"
#include "Util.hpp"
#include "Version.hpp"

#include <gtx/matrix_decompose.hpp>
#include <ranges>

using MultiViewPatchFn = int (*)(uint32_t*, uint32_t, uint32_t*, uint32_t*, uint32_t, uint32_t, int8_t);
using MultiViewOptimizeFn = int (*)(uint32_t*, uint32_t, uint32_t*, uint32_t*);

// Compilation unit global variables
namespace g {
    static std::vector<std::tuple<IDirect3DSurface9*, IDirect3DSurface9*>> surfaces;
    WNDPROC wndproc;

    static MultiViewPatchFn spirv_change_multiview_access;
    static MultiViewOptimizeFn spirv_optimize_multiview;

    static std::vector<IDirect3DVertexShader9*> base_game_shaders;
    static std::vector<IDirect3DVertexShader9*> base_game_multiview_shaders;
    static std::vector<IDirect3DVertexShader9*> external_shaders;
    static std::vector<IDirect3DVertexShader9*> external_multiview_shaders;
    static int failed_multiview_base_game_shaders;
    static int failed_multiview_external_shaders;
    static int failed_multiview_btb_shaders;
    static int failed_multiview_btb_shader_optimizations;
}

namespace dx {
    namespace shader {
        static M4 current_projection_matrix;
        static M4 current_projection_matrix_inverse;
    }

    namespace fixedfunction {
        static D3DMATRIX current_projection_matrix[3];
        static D3DMATRIX current_view_matrix[3];
    }

    using rbr::GameMode;

    LRESULT CALLBACK wndproc(HWND hWindow, UINT uMsg, WPARAM wParam, LPARAM lParam)
    {
        ui::wndproc(hWindow, uMsg, wParam, lParam);
        return g::wndproc(hWindow, uMsg, wParam, lParam);
    }

    static bool optimize_spirv_shader(IDirect3DVertexShader9* s)
    {
        uint32_t spirv_size;
        g::d3d_dxvk->GetSPIRVShaderCode(s, nullptr, &spirv_size);

        std::vector<uint32_t> spirv;
        spirv.resize(spirv_size);
        g::d3d_dxvk->GetSPIRVShaderCode(s, spirv.data(), &spirv_size);

        uint32_t patched_spirv_size;
        if (g::spirv_optimize_multiview(spirv.data(), spirv.size(), nullptr, &patched_spirv_size) != 0) {
            return false;
        }

        std::vector<uint32_t> patched_spirv;
        patched_spirv.resize(patched_spirv_size);
        if (g::spirv_optimize_multiview(spirv.data(), spirv.size(), patched_spirv.data(), &patched_spirv_size) != 0) {
            return false;
        }

        g::d3d_dxvk->PatchSPIRVToVertexShader(s, patched_spirv.data(), patched_spirv_size);

        return true;
    }

    static bool patch_spirv_shader(IDirect3DVertexShader9* s, uint32_t f_idx, uint32_t data_start_register, bool optimize)
    {
        uint32_t spirv_size;
        g::d3d_dxvk->GetSPIRVShaderCode(s, nullptr, &spirv_size);

        std::vector<uint32_t> spirv;
        spirv.resize(spirv_size);
        g::d3d_dxvk->GetSPIRVShaderCode(s, spirv.data(), &spirv_size);

        uint32_t patched_spirv_size;
        if (g::spirv_change_multiview_access(spirv.data(), spirv.size(), nullptr, &patched_spirv_size, f_idx, data_start_register, optimize) != 0) {
            return false;
        }

        std::vector<uint32_t> patched_spirv;
        patched_spirv.resize(patched_spirv_size);
        if (g::spirv_change_multiview_access(spirv.data(), spirv.size(), patched_spirv.data(), &patched_spirv_size, f_idx, data_start_register, optimize) != 0) {
            return false;
        }

        g::d3d_dxvk->PatchSPIRVToVertexShader(s, patched_spirv.data(), patched_spirv_size);

        return true;
    }

    static bool patch_spirv_shader_registers(IDirect3DVertexShader9* s)
    {
        // Make room for the extra data
        g::d3d_dxvk->SetShaderConstantCount(s, g::base_shader_data_end_register * 2);

        // MVP matrix
        if (!patch_spirv_shader(s, 0, g::base_shader_data_end_register, false)) {
            char hash[64] = { 0 };
            g::d3d_dxvk->GetShaderHash(s, (char**)&hash);
            dbg(std::format("Error patching a shader: {}", hash));
            return false;
        }

        // Skybox/fog
        if (!patch_spirv_shader(s, 20, g::base_shader_data_end_register, true)) {
            char hash[64] = { 0 };
            g::d3d_dxvk->GetShaderHash(s, (char**)&hash);
            dbg(std::format("Error patching a shader: {}", hash));
            return false;
        }

        return true;
    }

    bool add_vertex_shader(IDirect3DVertexShader9* shader)
    {
        UINT fn_size;

        if (shader->GetFunction(nullptr, &fn_size) != D3D_OK) {
            dbg("Failed to get vertex shader function");
            return false;
        }

        std::vector<DWORD> bytecode(fn_size / sizeof(DWORD));
        if (shader->GetFunction(bytecode.data(), &fn_size) != D3D_OK) {
            dbg("Failed to get vertex shader function");
            return false;
        }

        // Pop one off the end as we're adding more bytecode
        bytecode.pop_back();

        // Add a zero-length comment opcode in the shader code to make DXVK
        // handle this as a new shader and not reuse the one we just created
        bytecode.push_back(65534);
        bytecode.push_back(65535);

        // Treat shaders from other plugins as base game shaders
        // Nobody will want to edit BTB shaders :D
        g::base_game_shaders.push_back(shader);

        IDirect3DVertexShader9* modified_shader;
        const auto ret = g::hooks::create_vertex_shader.call(g::d3d_dev, bytecode.data(), &modified_shader);
        if (patch_spirv_shader_registers(modified_shader)) {
            g::base_game_multiview_shaders.push_back(modified_shader);
        } else {
            // If the patching fails, just use the original shader
            // This will probably cause rendering glitches but should not crash the game
            g::base_game_multiview_shaders.push_back(shader);
            g::failed_multiview_external_shaders++;
        }

        return true;
    }

    HRESULT __stdcall CreateVertexShader(IDirect3DDevice9* This, const DWORD* pFunction, IDirect3DVertexShader9** ppShader)
    {
        if (!g::spirv_change_multiview_access || !g::spirv_optimize_multiview) {
            if (auto patcher = LoadLibrary("Plugins/openRBRTriples/multiviewpatcher.dll"); patcher) {
                g::spirv_change_multiview_access = reinterpret_cast<MultiViewPatchFn>(GetProcAddress(patcher, "ChangeSPIRVMultiViewDataAccessLocation"));
                g::spirv_optimize_multiview = reinterpret_cast<MultiViewOptimizeFn>(GetProcAddress(patcher, "OptimizeSPIRV"));
            }
        }

        static int i = 0;

        auto ret = g::hooks::create_vertex_shader.call(g::d3d_dev, pFunction, ppShader);
        if (i < 40) {
            // These are the base game shaders for RBR that need
            // to be patched with the triples projection.
            g::base_game_shaders.push_back(*ppShader);
        } 

        // Determine shader bytecode length. Valid shaders end at double word with value 65535.
        const DWORD* pp;
        for (pp = pFunction; *pp != 65535; ++pp) { }

        std::vector<DWORD> bytecode(pFunction, pp);

        // Add a zero-length comment opcode in the shader code to make DXVK
        // handle this as a new shader and not reuse the one we just created
        bytecode.push_back(65534);
        bytecode.push_back(65535);

        // Create the same shader again for multiview patching
        IDirect3DVertexShader9* multiview_shader;
        ret |= g::hooks::create_vertex_shader.call(g::d3d_dev, bytecode.data(), &multiview_shader);

        if (i < 40) {
            g::base_game_multiview_shaders.push_back(multiview_shader);
        }

        i++;
        if (i == 40) {
            // Base game shaders are loaded, patch them for multiview and run the SPIR-V optimizer

            // Maximum number of float constants that is discovered to be present in a shader.
            g::base_shader_data_end_register = 110;

            for (auto j = 0; j < i; ++j) {
                const auto original_shader = g::base_game_shaders[j];
                const auto multiview_shader = g::base_game_multiview_shaders[j];

                if (!patch_spirv_shader_registers(multiview_shader)) {
                    // If the patching fails, use the original shader
                    // This will probably cause rendering glitches but should not crash the game
                    g::base_game_multiview_shaders[j] = original_shader;
                    g::failed_multiview_base_game_shaders++;
                }
            }
        }

        return ret;
    }

    HRESULT __stdcall GetVertexShader(IDirect3DDevice9* This, IDirect3DVertexShader9** pShader)
    {
        const auto ret = g::hooks::get_vertex_shader.call(This, pShader);
        if (g::cfg.multiview_rendering) {
            auto shader_it = std::find(g::base_game_shaders.cbegin(), g::base_game_shaders.cend(), *pShader);
            if (shader_it != g::base_game_shaders.cend()) {
                const auto index = std::distance(g::base_game_shaders.cbegin(), shader_it);
                auto shader = g::base_game_multiview_shaders[index];
                shader->AddRef();
                (*pShader)->Release();
                *pShader = shader;
                return ret;
            }
        }

        return ret;
    }

    HRESULT __stdcall SetVertexShader(IDirect3DDevice9* This, IDirect3DVertexShader9* pShader)
    {
        IDirect3DVertexShader9* shader = pShader;
        if (g::cfg.multiview_rendering) {
            auto shader_it = std::find(g::base_game_shaders.cbegin(), g::base_game_shaders.cend(), pShader);
            if (shader_it != g::base_game_shaders.cend()) {
                const auto index = std::distance(g::base_game_shaders.cbegin(), shader_it);
                shader = g::base_game_multiview_shaders[index];
            }
        }

        return g::hooks::set_vertex_shader.call(This, shader);
    }


    void set_render_target(RenderTarget tgt, bool clear)
    {
        const auto& surface = g::surfaces[tgt];
        IDirect3DSurface9* rt = std::get<0>(surface);
        IDirect3DSurface9* dt = std::get<1>(surface);

        if (rt && dt) {
            if (g::d3d_dev->SetRenderTarget(0, rt) != D3D_OK) {
                dbg("Failed to set render target");
            }
            if (g::d3d_dev->SetDepthStencilSurface(dt) != D3D_OK) {
                dbg("Failed to set depth surface");
            }
            if (clear && g::d3d_dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 1.0, 0) != D3D_OK) {
                dbg("Failed to clear surface");
            }
            g::current_render_target = tgt;
        }
    }

    HRESULT __stdcall Present(IDirect3DDevice9* This, const RECT* pSourceRect, const RECT* pDestRect, HWND hDestWindowOverride, const RGNDATA* pDirtyRegion)
    {
        IDirect3DSurface9* back_buffer;
        if (g::swapchain->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &back_buffer) != D3D_OK) {
            return 0;
        }

        for (const auto& [i, c] : enumerate(g::cfg.cameras)) {
            if (!c.has_value()) {
                continue;
            }

            // Primary (center) screen dictates the maximum width/height that can be used
            RECT src = {
                std::max(c->crop.x, 0),
                std::max(c->crop.y, 0),
                std::min(g::cfg.cameras[Primary]->w(), c->crop.x + c->w()),
                std::min(g::cfg.cameras[Primary]->h(), c->crop.y + c->h())
            };

            const auto leftWidth = g::cfg.cameras[Left].and_then([](const auto& cam) { return std::optional(cam.w()); }).value_or(0);
            const auto centerWidth = g::cfg.cameras[Primary].and_then([](const auto& cam) { return std::optional(cam.w()); }).value_or(0);

            uint32_t dstx;
            if (i == Left) {
                dstx = 0;
            } else if (i == Primary) {
                dstx = leftWidth;
            } else {
                dstx = leftWidth + centerWidth;
            }

            RECT dst = { static_cast<LONG>(dstx), c->y(), static_cast<LONG>(dstx + c->w()), c->y() + c->h() };
            if (g::cfg.multiview_rendering) {
                if (const auto ret = g::d3d_dxvk->CopySurfaceLayer(std::get<0>(g::surfaces[Primary]), &src, back_buffer, &dst, i); ret != D3D_OK) {
                    dbg(std::format("CopySurfaceLayer #{} failed: {}", i, ret));
                }
            } else if (const auto ret = g::d3d_dev->StretchRect(std::get<0>(g::surfaces[i]), &src, back_buffer, &dst, D3DTEXF_NONE); ret != D3D_OK) {
                dbg(std::format("StretchRect #{} failed: {}", i, ret));
                if (rbr::get_game_mode() == GameMode::Starting) {
                    std::string screen_name;
                    switch (i) {
                        case Primary: screen_name = "middle"; break;
                        case Left: screen_name = "left"; break;
                        case Right: screen_name = "right"; break;
                        default: screen_name = "unknown"; break;
                    }
                    MessageBoxA(nullptr, std::format("Unable to draw the screens correctly. Please check the validity of openRBRTriples.toml\nThe issue occurred with {} screen", screen_name).c_str(), "Screen configuration error", MB_OK);
                    throw std::runtime_error("Screen configuration error");
                }
            }
        }

        ui::present(back_buffer);

        back_buffer->Release();

        auto ret = g::swapchain->Present(nullptr, nullptr, nullptr, nullptr, 0);

        return ret;
    }

    M4 get_rotation_matrix(RenderTarget tgt)
    {
        float angle = 0.0;
        auto main_menu_camera_tweak = glm::identity<M4>();
        if (rbr::is_rendering()) {
            if (rbr::get_game_mode() == GameMode::MainMenu) {
                // The main menu camera looks weird. This is an attempt to make it look like normal.
                main_menu_camera_tweak = glm::translate(glm::mat4x4(1.0f), glm::vec3(0, -1.5f, 2.0f)) * glm::mat4_cast(glm::angleAxis(glm::radians(-20.0f), glm::vec3 { 1, 0, 0 }));
            }
            angle = static_cast<float>(g::calculated_screen_angle[tgt]);
            angle += static_cast<float>(glm::radians(g::cfg.cameras[tgt]->angle_adjustment));
            if (tgt == RenderTarget::Right) {
                angle = -angle;
            }
        }
        return glm::rotate(glm::identity<M4>(), angle, { 0, 1, 0 }) * main_menu_camera_tweak;
    }

    HRESULT __stdcall SetVertexShaderConstantF(IDirect3DDevice9* This, UINT StartRegister, const float* pConstantData, UINT Vector4fCount)
    {
        IDirect3DVertexShader9* shader;
        if (auto ret = g::d3d_dev->GetVertexShader(&shader); ret != D3D_OK) {
            dbg("Could not get vertex shader");
            return ret;
        }

        auto is_base_shader = true;
        if (rbr::is_on_btb_stage()) {
            is_base_shader = std::find(g::base_game_shaders.cbegin(), g::base_game_shaders.cend(), shader) != g::base_game_shaders.end();
        }
        if (shader)
            shader->Release();

        auto reg = g::cfg.multiview_rendering ? StartRegister + g::base_shader_data_end_register : StartRegister;
        if (is_base_shader && Vector4fCount == 4) {
            if (StartRegister == 0) {
                const auto orig = glm::transpose(m4_from_shader_constant_ptr(pConstantData));
                const auto mv = shader::current_projection_matrix_inverse * orig;
                const auto mvp = glm::transpose(g::projection_matrix[RenderTarget::Primary] * get_rotation_matrix(RenderTarget::Primary) * mv);
                auto ret = g::hooks::set_vertex_shader_constant_f.call(g::d3d_dev, reg, glm::value_ptr(mvp), Vector4fCount);

                if (g::cfg.multiview_rendering) {
                    const auto mvp_left = glm::transpose(g::projection_matrix[RenderTarget::Left] * get_rotation_matrix(RenderTarget::Left) * mv);
                    ret |= g::hooks::set_vertex_shader_constant_f.call(g::d3d_dev, reg + 4, glm::value_ptr(mvp_left), Vector4fCount);

                    const auto mvp_right = glm::transpose(g::projection_matrix[RenderTarget::Left] * get_rotation_matrix(RenderTarget::Right) * mv);
                    ret |= g::hooks::set_vertex_shader_constant_f.call(g::d3d_dev, reg + 8, glm::value_ptr(mvp_right), Vector4fCount);
                }
                return ret;
            } else if (StartRegister == 20) {
                // Sky/fog
                const auto orig = glm::transpose(m4_from_shader_constant_ptr(pConstantData));
                const auto m = glm::transpose(get_rotation_matrix(RenderTarget::Primary) * orig);
                auto ret = g::hooks::set_vertex_shader_constant_f.call(g::d3d_dev, reg, glm::value_ptr(m), Vector4fCount);
                if (g::cfg.multiview_rendering) {
                    const auto m_left = glm::transpose(get_rotation_matrix(RenderTarget::Left) * orig);
                    const auto m_right = glm::transpose(get_rotation_matrix(RenderTarget::Right) * orig);
                    ret |= g::hooks::set_vertex_shader_constant_f.call(g::d3d_dev, reg + 4, glm::value_ptr(m_left), Vector4fCount);
                    ret |= g::hooks::set_vertex_shader_constant_f.call(g::d3d_dev, reg + 8, glm::value_ptr(m_right), Vector4fCount);
                }
                return ret;
            }
        }
        return g::hooks::set_vertex_shader_constant_f.call(g::d3d_dev, StartRegister, pConstantData, Vector4fCount);
    }

    HRESULT __stdcall SetTransform(IDirect3DDevice9* This, D3DTRANSFORMSTATETYPE State, const D3DMATRIX* pMatrix)
    {
        if (rbr::is_rendering() && State == D3DTS_PROJECTION) {
            shader::current_projection_matrix = m4_from_d3d(*pMatrix);
            shader::current_projection_matrix_inverse = glm::inverse(shader::current_projection_matrix);

            const auto tgt = g::current_render_target.value_or(RenderTarget::Primary);
            fixedfunction::current_projection_matrix[tgt] = d3d_from_m4(g::projection_matrix[tgt]);
            auto ret = g::hooks::set_transform.call(g::d3d_dev, State, &fixedfunction::current_projection_matrix[tgt]);
            if (g::cfg.multiview_rendering) {
                fixedfunction::current_projection_matrix[RenderTarget::Left] = d3d_from_m4(g::projection_matrix[RenderTarget::Left]);
                ret |= g::hooks::set_transform.call(g::d3d_dev, D3DTS_PROJECTION_LEFT, &fixedfunction::current_projection_matrix[RenderTarget::Left]);
                fixedfunction::current_projection_matrix[RenderTarget::Right] = d3d_from_m4(g::projection_matrix[RenderTarget::Right]);
                ret |= g::hooks::set_transform.call(g::d3d_dev, D3DTS_PROJECTION_RIGHT, &fixedfunction::current_projection_matrix[RenderTarget::Right]);
            }
            return ret;
        } else if (rbr::is_rendering() && State == D3DTS_VIEW) {
            const auto m = m4_from_d3d(*pMatrix);
            const auto tgt = g::current_render_target.value_or(RenderTarget::Primary);
            fixedfunction::current_view_matrix[tgt] = d3d_from_m4(get_rotation_matrix(tgt) * m);
            auto ret = g::hooks::set_transform.call(g::d3d_dev, State, &fixedfunction::current_view_matrix[tgt]);
            if (g::cfg.multiview_rendering) {
                fixedfunction::current_view_matrix[RenderTarget::Left] = d3d_from_m4(get_rotation_matrix(RenderTarget::Left) * m);
                ret |= g::hooks::set_transform.call(g::d3d_dev, D3DTS_VIEW_LEFT, &fixedfunction::current_view_matrix[RenderTarget::Left]);
                fixedfunction::current_view_matrix[RenderTarget::Right] = d3d_from_m4(get_rotation_matrix(RenderTarget::Right) * m);
                ret |= g::hooks::set_transform.call(g::d3d_dev, D3DTS_VIEW_RIGHT, &fixedfunction::current_view_matrix[RenderTarget::Right]);
            }
            return ret;
        }

        return g::hooks::set_transform.call(g::d3d_dev, State, pMatrix);
    }

    HRESULT __stdcall BTB_SetRenderTarget(IDirect3DDevice9* This, DWORD RenderTargetIndex, IDirect3DSurface9* pRenderTarget)
    {
        // This was found purely by luck after testing all kinds of things.
        // For some reason, if this call is called with the original This pointer (from RBRRX)
        // plugins switching the render target (i.e. RBRHUD) will cause the stage geometry
        // to not be rendered at all. Routing the call to the D3D device created by openRBRTriples,
        // it seems to work correctly.
        return g::d3d_dev->SetRenderTarget(RenderTargetIndex, pRenderTarget);
    }

    HRESULT __stdcall DrawPrimitive(IDirect3DDevice9* This, D3DPRIMITIVETYPE PrimitiveType, UINT StartVertex, UINT PrimitiveCount)
    {
        if (rbr::is_on_btb_stage()) {
            IDirect3DVertexShader9* shader;
            g::d3d_dev->GetVertexShader(&shader);

            if (shader) {
                // Shader #39 causes strange "shadows" on BTB stages
                // Probably some projection matrix issue, but changing the projection matrix like
                // we do normally had no effect, so on BTB stages we just won't draw this primitive with this shader.
                auto should_skip_drawing = shader == g::base_game_shaders[39];
                shader->Release();
                if (should_skip_drawing) {
                    return 0;
                }
            }
        }
        return g::hooks::draw_primitive.call(This, PrimitiveType, StartVertex, PrimitiveCount);
    }

    HRESULT __stdcall CreateDevice(
        IDirect3D9* This,
        UINT Adapter,
        D3DDEVTYPE DeviceType,
        HWND hFocusWindow,
        DWORD BehaviorFlags,
        D3DPRESENT_PARAMETERS* pPresentationParameters,
        IDirect3DDevice9** ppReturnedDeviceInterface)
    {
        IDirect3DDevice9* dev = nullptr;

        if (g::cfg.multiview_rendering) {
            BehaviorFlags |= 0x10000;
            BehaviorFlags |= 3; // view mask
        }

        auto ret = g::hooks::create_device.call(This, Adapter, DeviceType, hFocusWindow, BehaviorFlags, pPresentationParameters, &dev);
        if (FAILED(ret)) {
            dbg("D3D initialization failed: CreateDevice");
            return ret;
        }
        *ppReturnedDeviceInterface = dev;

        const auto w = pPresentationParameters->BackBufferWidth;
        const auto h = pPresentationParameters->BackBufferHeight;
        try {
            g::cfg = g::saved_cfg = Config::from_path("Plugins", { 0, 0, w, h });
        } catch (const std::runtime_error& e) {
            dbg(e.what());
            MessageBoxA(hFocusWindow, e.what(), "Config error", MB_OK);
        }

        RECT rect = {};
        GetWindowRect(hFocusWindow, &rect);

        auto devvtbl = get_vtable<IDirect3DDevice9Vtbl>(dev);
        try {
            g::hooks::set_vertex_shader_constant_f = Hook(devvtbl->SetVertexShaderConstantF, SetVertexShaderConstantF);
            g::hooks::set_transform = Hook(devvtbl->SetTransform, SetTransform);
            g::hooks::present = Hook(devvtbl->Present, Present);
            g::hooks::create_vertex_shader = Hook(devvtbl->CreateVertexShader, CreateVertexShader);
            g::hooks::get_vertex_shader = Hook(devvtbl->GetVertexShader, GetVertexShader);
            g::hooks::set_vertex_shader = Hook(devvtbl->SetVertexShader, SetVertexShader);
            g::hooks::draw_primitive = Hook(devvtbl->DrawPrimitive, DrawPrimitive);
        } catch (const std::runtime_error& e) {
            dbg(e.what());
            MessageBoxA(hFocusWindow, e.what(), "Hooking failed", MB_OK);
        }

        g::main_window = hFocusWindow;
        g::d3d_dev = dev;
        Direct3DCreateVR(dev, &g::d3d_dxvk);
        g::d3d_dxvk->EnableMultiView(g::cfg.multiview_rendering);

        g::surfaces.resize(g::cfg.cameras.size());
        auto total_width = 0;
        for (const auto& [i, c] : enumerate(g::cfg.cameras)) {
            if (!c.has_value()) {
                continue;
            }

            auto msaa = pPresentationParameters->MultiSampleType;
            if (g::cfg.aa_center_screen_only && i != RenderTarget::Primary) {
                msaa = D3DMULTISAMPLE_NONE;
            }

            // Make all render targets the size of the main window
            // If the side screens are smaller, the view will be cropped
            create_render_target(
                dev,
                &std::get<0>(g::surfaces[i]),
                &std::get<1>(g::surfaces[i]),
                pPresentationParameters->BackBufferFormat,
                pPresentationParameters->AutoDepthStencilFormat,
                msaa,
                g::cfg.cameras[Primary]->w(),
                g::cfg.cameras[Primary]->h(),
                i == RenderTarget::Primary ? g::cfg.multiview_rendering : false);

            // Calculate total_width for creating a swapchain for a large (combined width) window
            total_width += g::cfg.cameras[i]->w();
        }

        pPresentationParameters->hDeviceWindow = g::main_window;
        pPresentationParameters->BackBufferWidth = total_width;
        pPresentationParameters->BackBufferHeight = g::cfg.cameras[Primary]->h();

        ret = dev->CreateAdditionalSwapChain(pPresentationParameters, &g::swapchain);
        if (FAILED(ret)) {
            dbg("D3D initialization failed: CreateAdditionalSwapChain");
            return ret;
        }

        // Initialize RBR pointers here, as it's too early to do this in the plugin constructor
        auto handle = GetModuleHandle("Plugins\\rbr_rx.dll");
        if (handle) {
            auto rx_addr = reinterpret_cast<uintptr_t>(handle);
            g::btb_track_status_ptr = reinterpret_cast<uint8_t*>(rx_addr + rbr_rx::TRACK_STATUS_OFFSET);

            IDirect3DDevice9Vtbl* rbrrxdev = reinterpret_cast<IDirect3DDevice9Vtbl*>(rx_addr + rbr_rx::DEVICE_VTABLE_OFFSET);
            try {
                g::hooks::btb_set_render_target = Hook(rbrrxdev->SetRenderTarget, BTB_SetRenderTarget);
            } catch (const std::runtime_error& e) {
                dbg(e.what());
                MessageBoxA(hFocusWindow, e.what(), "Hooking failed", MB_OK);
            }
        }

        g::wndproc = reinterpret_cast<WNDPROC>(rbr::get_wndproc_addr());
        (void)reinterpret_cast<WNDPROC>(SetWindowLongPtrA(hFocusWindow, GWLP_WNDPROC, reinterpret_cast<uintptr_t>(wndproc)));
        ui::init(hFocusWindow, *ppReturnedDeviceInterface, pPresentationParameters->BackBufferWidth, pPresentationParameters->BackBufferHeight);

        return ret;
    }

    IDirect3D9* __stdcall Direct3DCreate9(UINT SDKVersion)
    {
        auto d3d = g::hooks::create.call(SDKVersion);
        if (!d3d) {
            dbg("Could not initialize D3D");
            return nullptr;
        }
        auto d3d_vtbl = get_vtable<IDirect3D9Vtbl>(d3d);
        try {
            g::hooks::create_device = Hook(d3d_vtbl->CreateDevice, CreateDevice);
        } catch (const std::runtime_error& e) {
            dbg(e.what());
            MessageBoxA(nullptr, e.what(), "Hooking failed", MB_OK);
        }
        return d3d;
    }
}
