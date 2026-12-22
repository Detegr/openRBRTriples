#include "Dx.hpp"
#include "Globals.hpp"
#include "IPlugin.h"
#include "RBR.hpp"
#include "Util.hpp"
#include "Version.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <gtx/matrix_decompose.hpp>
#include <ranges>
#include <sstream>

using MultiViewPatchFn = int (*)(uint32_t*, uint32_t, uint32_t*, uint32_t*, uint32_t, uint32_t, int8_t);
using MultiViewOptimizeFn = int (*)(uint32_t*, uint32_t, uint32_t*, uint32_t*);

// Compilation unit global variables
namespace g {
    static IDirect3DSurface9* resolved_layer = nullptr;
    static std::vector<std::tuple<IDirect3DSurface9*, IDirect3DSurface9*, IDirect3DTexture9*>> surfaces;
    WNDPROC wndproc;

    static MultiViewPatchFn spirv_change_multiview_access;
    static MultiViewOptimizeFn spirv_optimize_multiview;

    static std::vector<IDirect3DVertexShader9*> base_game_shaders;
    static std::vector<IDirect3DVertexShader9*> base_game_multiview_shaders;
    static std::vector<IDirect3DVertexShader9*> external_shaders;
    static std::vector<IDirect3DVertexShader9*> external_multiview_shaders;
    static int failed_multiview_base_game_shaders;
    static int failed_multiview_external_shaders;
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

    static int int_or_default(const std::string& value, int def)
    {
        try {
            return std::stoi(value);
        } catch (const std::exception&) {
            return def;
        }
    }

    struct DxvkConfig {
        D3DMULTISAMPLE_TYPE msaa;
        int anisotropy = 0;

        void apply_dxvk_conf()
        {
            std::ifstream dxvk_config("dxvk.conf");
            std::string line;
            while (std::getline(dxvk_config, line)) {
                const auto end = std::remove_if(line.begin(), line.end(), [](unsigned char ch) { return std::isspace(ch); });
                const auto s = std::string(line.begin(), end);
                if (s.starts_with("d3d9.forceSwapchainMSAA")) {
                    std::stringstream ss { s };
                    std::string key, value;
                    std::getline(ss, key, '=');
                    std::getline(ss, value);
                    msaa = static_cast<D3DMULTISAMPLE_TYPE>(std::max(0, int_or_default(value, 0)));
                }
                if (s.starts_with("d3d9.samplerAnisotropy")) {
                    std::stringstream ss { s };
                    std::string key, value;
                    std::getline(ss, key, '=');
                    std::getline(ss, value);
                    anisotropy = std::max(int_or_default(value, 0), 0);
                }
            }
        }
    };

    LRESULT CALLBACK wndproc(HWND hWindow, UINT uMsg, WPARAM wParam, LPARAM lParam)
    {
        ui::wndproc(hWindow, uMsg, wParam, lParam);
        return g::wndproc(hWindow, uMsg, wParam, lParam);
    }

    static bool patch_spirv_shader_registers(IDirect3DVertexShader9* s)
    {
        g::d3d_dxvk->SetMultiViewConstantRemap(s, 0, 4, g::base_shader_data_end_register);
        g::d3d_dxvk->SetMultiViewConstantRemap(s, 20, 4, g::base_shader_data_end_register + 20);
        return true;
    }

    bool add_vertex_shader(IDirect3DVertexShader9* shader)
    {
        patch_spirv_shader_registers(shader);
        g::base_game_multiview_shaders.push_back(shader);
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
        if (is_using_multiview_rendering()) {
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
        if (is_using_multiview_rendering()) {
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

        if (g::current_render_target == RenderTarget::UI) {
            IDirect3DSurface9* old_rt;
            if (g::d3d_dev->GetRenderTarget(0, &old_rt) == D3D_OK) {
                old_rt->Release();
            }
        }

        IDirect3DSurface9* rt = std::get<0>(surface);
        IDirect3DSurface9* dt = std::get<1>(surface);
        IDirect3DTexture9* tex = std::get<2>(surface);

        if (dt) {
            if (g::d3d_dev->SetDepthStencilSurface(dt) != D3D_OK) {
                dbg("Failed to set depth surface");
            }
        }
        if (tex) {
            if (tex->GetSurfaceLevel(0, &rt) != D3D_OK) {
                dbg("Failed to get render target surface level");
            }
        }
        if (rt) {
            if (g::d3d_dev->SetRenderTarget(0, rt) != D3D_OK) {
                dbg("Failed to set render target");
            }
        }

        if (clear && g::d3d_dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 1.0, 0) != D3D_OK) {
            dbg("Failed to clear surface");
        }

        g::current_render_target = tgt;
    }

    static void render_ui_texture(IDirect3DSurface9* surface, RECT src, RECT dst)
    {
        auto tex = std::get<2>(g::surfaces[RenderTarget::UI]);

        D3DSURFACE_DESC desc;
        tex->GetLevelDesc(0, &desc);

        struct Vertex {
            float x, y, z, rhw, u, v;
        };
        const float l = dst.left - 0.5f, t = dst.top - 0.5f;
        const float r = dst.right - 0.5f, b = dst.bottom - 0.5f;
        const float u0 = float(src.left) / desc.Width, v0 = float(src.top) / desc.Height;
        const float u1 = float(src.right) / desc.Width, v1 = float(src.bottom) / desc.Height;
        const Vertex quad[4] = {
            { l, t, 0.0f, 1.0f, u0, v0 },
            { r, t, 0.0f, 1.0f, u1, v0 },
            { l, b, 0.0f, 1.0f, u0, v1 },
            { r, b, 0.0f, 1.0f, u1, v1 },
        };

        IDirect3DStateBlock9* sb = nullptr;
        IDirect3DSurface9* old_rt = nullptr;
        IDirect3DSurface9* old_depth = nullptr;

        if (g::d3d_dev->CreateStateBlock(D3DSBT_ALL, &sb) != D3D_OK) {
            dbg("render_overlay: Could not create state block");
            return;
        }

        if (g::d3d_dev->GetRenderTarget(0, &old_rt) != D3D_OK) {
            dbg("render_ui_texture: could not get render target");
            return;
        }

        if (g::d3d_dev->GetDepthStencilSurface(&old_depth) != D3D_OK) {
            dbg("render_ui_texture: Could not get depth stencil surface");
            old_rt->Release();
            return;
        }

        g::d3d_dev->SetDepthStencilSurface(nullptr);
        g::d3d_dev->SetRenderTarget(0, surface);
        g::d3d_dev->SetVertexShader(nullptr);
        g::d3d_dev->SetPixelShader(nullptr);
        g::d3d_dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
        g::d3d_dev->SetTexture(0, tex);

        g::d3d_dev->SetRenderState(D3DRS_ZENABLE, FALSE);
        g::d3d_dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        g::d3d_dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        g::d3d_dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        g::d3d_dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
        g::d3d_dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        g::d3d_dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        g::d3d_dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        g::d3d_dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
        g::d3d_dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);

        g::d3d_dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        g::d3d_dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        g::d3d_dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        g::d3d_dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        g::d3d_dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        g::d3d_dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        g::d3d_dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);

        if (g::d3d_dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex)) != D3D_OK) {
            dbg("Could not draw UI layer");
        }

        g::d3d_dev->SetRenderTarget(0, old_rt);
        old_rt->Release();

        g::d3d_dev->SetDepthStencilSurface(old_depth);
        old_depth->Release();

        sb->Apply();
        sb->Release();
    }

    static void render_overlay(IDirect3DSurface9* back_buffer, const RECT* screens)
    {
        if (!g::overlay_callback) {
            return;
        }

        D3DSURFACE_DESC desc;
        D3DVIEWPORT9 old_viewport;
        IDirect3DSurface9* old_rt;
        IDirect3DSurface9* old_depth;
        IDirect3DStateBlock9* sb;

        if (back_buffer->GetDesc(&desc) != D3D_OK) {
            dbg("render_overlay: Could not get back buffer descriptor");
            return;
        }

        if (g::d3d_dev->GetViewport(&old_viewport) != D3D_OK) {
            dbg("render_overlay: Could not get viewport");
            return;
        }

        if (g::d3d_dev->CreateStateBlock(D3DSBT_ALL, &sb) != D3D_OK) {
            dbg("render_overlay: Could not create state block");
            return;
        }

        if (g::d3d_dev->GetRenderTarget(0, &old_rt) != D3D_OK) {
            dbg("render_overlay: Could not get render target");
            sb->Release();
            return;
        }

        if (g::d3d_dev->GetDepthStencilSurface(&old_depth) != D3D_OK) {
            dbg("render_overlay: Could not get depth stencil surface");
            sb->Release();
            return;
        }

        g::d3d_dev->SetDepthStencilSurface(nullptr);

        const D3DVIEWPORT9 viewport = { 0, 0, desc.Width, desc.Height, 0.0f, 1.0f };
        auto hr = g::d3d_dev->SetRenderTarget(0, back_buffer);
        hr |= g::d3d_dev->SetViewport(&viewport);
        hr |= g::d3d_dev->BeginScene();

        if (hr == D3D_OK) {
            OverlayFrame frame = {
                .device = g::d3d_dev,
                .window = g::main_window,
                .width = desc.Width,
                .height = desc.Height,
                .screens = { screens[0], screens[1], screens[2] },
            };

            g::d3d_dev->SetRenderState(D3DRS_ZENABLE, FALSE);
            g::d3d_dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
            g::d3d_dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);

            g::overlay_callback(&frame);

            g::d3d_dev->EndScene();
        }

        g::d3d_dev->SetRenderTarget(0, old_rt);
        old_rt->Release();

        g::d3d_dev->SetDepthStencilSurface(old_depth);
        old_depth->Release();

        sb->Apply();
        sb->Release();

        g::d3d_dev->SetViewport(&old_viewport);
    }

    static void draw_surface_to_back_buffer(IDirect3DSurface9* source, const RECT& src, IDirect3DSurface9* back_buffer, const RECT& dst, size_t screen, GameMode game_mode)
    {
        if (const auto ret = g::d3d_dev->StretchRect(source, &src, back_buffer, &dst, D3DTEXF_NONE); ret != D3D_OK) {
            dbg(std::format("StretchRect #{} failed: {}", screen, ret));
            if (game_mode == GameMode::Starting) {
                std::string screen_name;
                switch (screen) {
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

    HRESULT __stdcall Present(IDirect3DDevice9* This, const RECT* pSourceRect, const RECT* pDestRect, HWND hDestWindowOverride, const RGNDATA* pDirtyRegion)
    {
        IDirect3DSurface9* back_buffer;
        if (g::swapchain->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &back_buffer) != D3D_OK) {
            return 0;
        }

        RECT screens[3] = { };
        RECT primary_src;
        RECT primary_dst;
        const auto game_mode = rbr::get_game_mode();
        const bool loading = game_mode == GameMode::Loading || game_mode == GameMode::Blackout || game_mode == GameMode::Starting || game_mode == GameMode::AfterLoad;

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
            screens[i] = dst;
            if (i == Primary) {
                primary_src = src;
                primary_dst = dst;
            } else if (loading) {
                continue;
            }

            if (is_using_multiview_rendering()) {
                const auto layer = multiview_layer(static_cast<RenderTarget>(i));
                auto multiview = std::get<0>(g::surfaces[Primary]);
                const auto msaa_enabled = g::resolved_layer != nullptr;

                if (msaa_enabled) {
                    // Resolve the full MSAA layer before cropping with StretchRect.
                    if (const auto ret = g::d3d_dxvk->CopySurfaceLayer(multiview, nullptr, g::resolved_layer, nullptr, layer); ret != D3D_OK) {
                        dbg(std::format("Resolving layer #{} failed: {}", layer, ret));
                        continue;
                    }
                    draw_surface_to_back_buffer(g::resolved_layer, src, back_buffer, dst, i, game_mode);
                } else {
                    if (const auto ret = g::d3d_dxvk->CopySurfaceLayer(multiview, &src, back_buffer, &dst, layer); ret != D3D_OK) {
                        dbg(std::format("CopySurfaceLayer #{} failed: {}", i, ret));
                    }
                }
            } else {
                draw_surface_to_back_buffer(std::get<0>(g::surfaces[i]), src, back_buffer, dst, i, game_mode);
            }
        }

        render_ui_texture(back_buffer, primary_src, primary_dst);
        render_overlay(back_buffer, screens);
        ui::present(back_buffer);

        if (loading) {
            // Fill the side screens with black while loading
            D3DSURFACE_DESC desc;
            if (back_buffer->GetDesc(&desc) == D3D_OK) {
                const auto width = static_cast<LONG>(desc.Width);
                const auto height = static_cast<LONG>(desc.Height);
                const RECT sides[] = {
                    { 0, 0, primary_dst.left, height },
                    { primary_dst.right, 0, width, height },
                };
                for (const auto& side : sides) {
                    if (side.left < side.right && g::d3d_dev->ColorFill(back_buffer, &side, D3DCOLOR_XRGB(0, 0, 0)) != D3D_OK) {
                        dbg("Could not blank side screen during loading");
                    }
                }
            } else {
                dbg("Could not get back buffer descriptor during loading");
            }
        }

        back_buffer->Release();

        auto ret = g::swapchain->Present(nullptr, nullptr, nullptr, nullptr, 0);

        return ret;
    }

    uint32_t multiview_layer(RenderTarget tgt)
    {
        for (const auto& [i, t] : enumerate(multiview_targets)) {
            if (t == tgt) {
                return static_cast<uint32_t>(i);
            }
        }

        return 0;
    }

    M4 get_rotation_matrix(RenderTarget tgt)
    {
        float angle = 0.0;
        auto main_menu_camera_tweak = glm::identity<M4>();
        if (rbr::is_rendering() && g::cfg.cameras[tgt].has_value()) {
            if (rbr::get_game_mode() == GameMode::MainMenu) {
                // The main menu camera looks weird. This is an attempt to make it look like normal.
                main_menu_camera_tweak = glm::translate(glm::mat4x4(1.0f), glm::vec3(0, -1.5f, 2.0f)) * glm::mat4_cast(glm::angleAxis(glm::radians(-20.0f), glm::vec3 { 1, 0, 0 }));
            }

            if (tgt != RenderTarget::Primary) {
                angle = glm::radians(static_cast<float>(g::cfg.screen_setup.side_angle));
            }

            angle += static_cast<float>(glm::radians(g::cfg.cameras[tgt]->angle_adjustment));
            if (tgt == RenderTarget::Right) {
                angle = -angle;
            }
        }
        return glm::rotate(glm::identity<M4>(), angle, { 0, 1, 0 }) * main_menu_camera_tweak;
    }

    M4 get_render_projection(RenderTarget tgt)
    {
        auto m = g::projection_matrix[tgt];
        if (g::reverse_z) {
            // z_ndc = A + B / z_view becomes 1 - z_ndc: A' = 1 - A, B' = -B
            m[2][2] = 1.0f - m[2][2];
            m[3][2] = -m[3][2];
        }
        return m;
    }

    M4 get_draw_projection(RenderTarget tgt)
    {
        auto m = get_render_projection(tgt);
        if ((g::projection_jitter[0] != 0.0f || g::projection_jitter[1] != 0.0f) && g::cfg.cameras[Primary].has_value()) {
            // All render targets are the size of the primary screen
            const auto& primary = *g::cfg.cameras[Primary];
            const auto w = static_cast<float>(primary.w());
            const auto h = static_cast<float>(primary.h());
            if (w > 0.0f && h > 0.0f) {
                // clip.xy += offset * clip.w, with the offset in normalized device coordinates (y up)
                const float x = 2.0f * g::projection_jitter[0] / w;
                const float y = -2.0f * g::projection_jitter[1] / h;
                for (int col = 0; col < 4; ++col) {
                    m[col][0] += x * m[col][3];
                    m[col][1] += y * m[col][3];
                }
            }
        }
        return m;
    }

    HRESULT __stdcall SetVertexShaderConstantF(IDirect3DDevice9* This, UINT StartRegister, const float* pConstantData, UINT Vector4fCount)
    {
        auto reg = is_using_multiview_rendering() ? StartRegister + g::base_shader_data_end_register : StartRegister;
        if (rbr::is_rendering_cube_map()) {
            // The environment cube map faces must be rendered with the game's own matrices
            auto ret = g::hooks::set_vertex_shader_constant_f.call(g::d3d_dev, StartRegister, pConstantData, Vector4fCount);
            if (is_using_multiview_rendering() && Vector4fCount == 4 && (StartRegister == 0 || StartRegister == 20)) {
                for (size_t k = 1; k < multiview_targets.size(); ++k) {
                    ret |= g::hooks::set_vertex_shader_constant_f.call(g::d3d_dev, reg + 4 * (k - 1), pConstantData, Vector4fCount);
                }
            }
            return ret;
        }
        if (Vector4fCount == 4) {
            const auto target = rbr::is_rendering() ? g::current_render_target.value_or(RenderTarget::Primary) : RenderTarget::Primary;
            if (StartRegister == 0) {
                const auto orig = glm::transpose(m4_from_shader_constant_ptr(pConstantData));
                const auto mv = shader::current_projection_matrix_inverse * orig;
                const auto mvp = glm::transpose(get_draw_projection(target) * get_rotation_matrix(target) * mv);
                auto ret = g::hooks::set_vertex_shader_constant_f.call(g::d3d_dev, StartRegister, glm::value_ptr(mvp), Vector4fCount);

                if (is_using_multiview_rendering()) {
                    const auto& views = multiview_targets;
                    for (size_t k = 1; k < views.size(); ++k) {
                        const auto tgt = views[k];
                        const auto mvp_extra = glm::transpose(get_draw_projection(tgt) * get_rotation_matrix(tgt) * mv);
                        ret |= g::hooks::set_vertex_shader_constant_f.call(g::d3d_dev, reg + 4 * (k - 1), glm::value_ptr(mvp_extra), Vector4fCount);
                    }
                }
                return ret;
            } else if (StartRegister == 20) {
                // Sky/fog
                const auto orig = glm::transpose(m4_from_shader_constant_ptr(pConstantData));
                const auto m = glm::transpose(get_rotation_matrix(target) * orig);
                auto ret = g::hooks::set_vertex_shader_constant_f.call(g::d3d_dev, StartRegister, glm::value_ptr(m), Vector4fCount);
                if (is_using_multiview_rendering()) {
                    const auto& views = multiview_targets;
                    for (size_t k = 1; k < views.size(); ++k) {
                        const auto m_extra = glm::transpose(get_rotation_matrix(views[k]) * orig);
                        ret |= g::hooks::set_vertex_shader_constant_f.call(g::d3d_dev, reg + 4 * (k - 1), glm::value_ptr(m_extra), Vector4fCount);
                    }
                }
                return ret;
            }
        }
        return g::hooks::set_vertex_shader_constant_f.call(g::d3d_dev, StartRegister, pConstantData, Vector4fCount);
    }

    HRESULT __stdcall SetTransform(IDirect3DDevice9* This, D3DTRANSFORMSTATETYPE State, const D3DMATRIX* pMatrix)
    {
        constexpr D3DTRANSFORMSTATETYPE proj_slots[] = { D3DTS_PROJECTION_LEFT, D3DTS_PROJECTION_RIGHT };
        constexpr D3DTRANSFORMSTATETYPE view_slots[] = { D3DTS_VIEW_LEFT, D3DTS_VIEW_RIGHT };

        if (rbr::is_rendering_cube_map()) {
            // Use the game's own matrices for the environment cube map faces, see SetVertexShaderConstantF
            return g::hooks::set_transform.call(g::d3d_dev, State, pMatrix);
        }

        if (rbr::is_rendering_car_shadow()) {
            // Use the game's own matrices for the car shadow
            // Otherwise it'll end up as a quad floating on top of the car
            if (is_using_multiview_rendering() && (State == D3DTS_PROJECTION || State == D3DTS_VIEW)) {
                const auto& slots = State == D3DTS_PROJECTION ? proj_slots : view_slots;
                for (size_t k = 1; k < multiview_targets.size(); ++k) {
                    g::hooks::set_transform.call(g::d3d_dev, slots[k - 1], pMatrix);
                }
            }
            return g::hooks::set_transform.call(g::d3d_dev, State, pMatrix);
        }

        if (rbr::is_rendering() && State == D3DTS_PROJECTION) {
            const auto projection = m4_from_d3d(*pMatrix);
            if (projection != shader::current_projection_matrix) {
                shader::current_projection_matrix = projection;
                shader::current_projection_matrix_inverse = glm::inverse(projection);
            }

            const auto tgt = g::current_render_target.value_or(RenderTarget::Primary);
            fixedfunction::current_projection_matrix[tgt] = d3d_from_m4(get_draw_projection(tgt));
            auto ret = g::hooks::set_transform.call(g::d3d_dev, State, &fixedfunction::current_projection_matrix[tgt]);
            if (is_using_multiview_rendering()) {
                const auto& views = multiview_targets;
                for (size_t k = 1; k < views.size(); ++k) {
                    const auto extra = views[k];
                    fixedfunction::current_projection_matrix[extra] = d3d_from_m4(get_draw_projection(extra));
                    ret |= g::hooks::set_transform.call(g::d3d_dev, proj_slots[k - 1], &fixedfunction::current_projection_matrix[extra]);
                }
            }
            return ret;
        } else if (rbr::is_rendering() && State == D3DTS_VIEW) {
            const auto m = m4_from_d3d(*pMatrix);
            const auto tgt = g::current_render_target.value_or(RenderTarget::Primary);
            fixedfunction::current_view_matrix[tgt] = d3d_from_m4(get_rotation_matrix(tgt) * m);
            auto ret = g::hooks::set_transform.call(g::d3d_dev, State, &fixedfunction::current_view_matrix[tgt]);
            if (is_using_multiview_rendering()) {
                const auto& views = multiview_targets;
                for (size_t k = 1; k < views.size(); ++k) {
                    const auto extra = views[k];
                    fixedfunction::current_view_matrix[extra] = d3d_from_m4(get_rotation_matrix(extra) * m);
                    ret |= g::hooks::set_transform.call(g::d3d_dev, view_slots[k - 1], &fixedfunction::current_view_matrix[extra]);
                }
            }
            return ret;
        }

        return g::hooks::set_transform.call(g::d3d_dev, State, pMatrix);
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

        const auto w = pPresentationParameters->BackBufferWidth;
        const auto h = pPresentationParameters->BackBufferHeight;
        try {
            g::cfg = g::saved_cfg = Config::from_path("Plugins", { 0, 0, w, h });
        } catch (const std::runtime_error& e) {
            dbg(e.what());
            MessageBoxA(hFocusWindow, e.what(), "Config error", MB_OK);
        }

        multiview_targets.clear();
        for (const auto tgt : screen_targets) {
            if (tgt < g::cfg.cameras.size() && g::cfg.cameras[tgt].has_value()) {
                multiview_targets.push_back(tgt);
            }
        }

        if (is_using_multiview_rendering()) {
            BehaviorFlags |= D3DCREATE_DXVK_MULTIVIEW;
            BehaviorFlags |= (static_cast<DWORD>(multiview_targets.size()) << 17); // view count
        }

        auto ret = g::hooks::create_device.call(This, Adapter, DeviceType, hFocusWindow, BehaviorFlags, pPresentationParameters, &dev);
        if (FAILED(ret)) {
            dbg("D3D initialization failed: CreateDevice");
            return ret;
        }
        *ppReturnedDeviceInterface = dev;

        RECT rect = { };
        GetWindowRect(hFocusWindow, &rect);

        auto devvtbl = get_vtable<IDirect3DDevice9Vtbl>(dev);
        try {
            g::hooks::set_vertex_shader_constant_f = Hook(devvtbl->SetVertexShaderConstantF, SetVertexShaderConstantF);
            g::hooks::set_transform = Hook(devvtbl->SetTransform, SetTransform);
            g::hooks::present = Hook(devvtbl->Present, Present);
            g::hooks::create_vertex_shader = Hook(devvtbl->CreateVertexShader, CreateVertexShader);
            g::hooks::get_vertex_shader = Hook(devvtbl->GetVertexShader, GetVertexShader);
            g::hooks::set_vertex_shader = Hook(devvtbl->SetVertexShader, SetVertexShader);
        } catch (const std::runtime_error& e) {
            dbg(e.what());
            MessageBoxA(hFocusWindow, e.what(), "Hooking failed", MB_OK);
        }

        g::main_window = hFocusWindow;
        g::d3d_dev = dev;
        Direct3DCreateExtensions(dev, &g::d3d_dxvk);

        DxvkConfig dxvk_cfg { pPresentationParameters->MultiSampleType };
        dxvk_cfg.apply_dxvk_conf();
        D3DCAPS9 caps{};
        if (dxvk_cfg.anisotropy > 0 && SUCCEEDED(dev->GetDeviceCaps(&caps))) {
            const auto anisotropy = std::min(static_cast<DWORD>(dxvk_cfg.anisotropy), caps.MaxAnisotropy);
            for (DWORD sampler = D3DVERTEXTEXTURESAMPLER0; sampler <= D3DVERTEXTEXTURESAMPLER3; ++sampler) {
                dev->SetSamplerState(sampler, D3DSAMP_MAXANISOTROPY, anisotropy);
            }
        }

        g::surfaces.resize(g::cfg.cameras.size() + 1);
        auto total_width = 0;
        for (const auto& [i, c] : enumerate(g::cfg.cameras)) {
            if (!c.has_value()) {
                continue;
            }

            auto msaa = dxvk_cfg.msaa;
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
                i == RenderTarget::Primary ? static_cast<uint32_t>(is_using_multiview_rendering() ? multiview_targets.size() : 0) : 0);

            // Calculate total_width for creating a swapchain for a large (combined width) window
            total_width += g::cfg.cameras[i]->w();
        }

        if (is_using_multiview_rendering() && dxvk_cfg.msaa != D3DMULTISAMPLE_NONE) {
            ret = dev->CreateRenderTarget(g::cfg.cameras[Primary]->w(), g::cfg.cameras[Primary]->h(),
                pPresentationParameters->BackBufferFormat, D3DMULTISAMPLE_NONE, 0, false, &g::resolved_layer, nullptr);
            if (FAILED(ret)) {
                dbg("D3D initialization failed: multiview resolve surface");
                return ret;
            }
        }

        auto ui_surface = &std::get<0>(g::surfaces[RenderTarget::UI]);
        *ui_surface = nullptr;
        auto ui_texture = &std::get<2>(g::surfaces[RenderTarget::UI]);
        g::d3d_dev->CreateTexture(g::cfg.cameras[Primary]->w(), g::cfg.cameras[Primary]->h(), 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8B8G8R8, D3DPOOL_DEFAULT, ui_texture, nullptr);

        pPresentationParameters->hDeviceWindow = g::main_window;
        pPresentationParameters->BackBufferWidth = total_width;
        pPresentationParameters->BackBufferHeight = g::cfg.cameras[Primary]->h();

        ret = dev->CreateAdditionalSwapChain(pPresentationParameters, &g::swapchain);
        if (FAILED(ret)) {
            dbg("D3D initialization failed: CreateAdditionalSwapChain");
            return ret;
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
