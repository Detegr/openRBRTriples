#include "Globals.hpp"

// Default initialization for global variables

namespace g {
    IPlugin* openrbrtriples;
    IRBRGame* game;
    HWND main_window;
    Config cfg;
    Config saved_cfg;
    bool draw_overlay_border;
    IDirect3DDevice9* d3d_dev;
    IDirect3DExtensions9* d3d_dxvk;
    std::vector<IDirect3DVertexShader9*> base_game_shaders;
    std::optional<RenderTarget> current_render_target;
    M4 projection_matrix[3];
    bool reverse_z;
    float projection_jitter[2];
    IDirect3DSwapChain9* swapchain;
    uint32_t base_shader_data_end_register;
    OverlayCallbackFn overlay_callback = nullptr;

    namespace hooks {
        // DirectX functions
        Hook<decltype(&Direct3DCreate9)> create;
        Hook<decltype(IDirect3D9Vtbl::CreateDevice)> create_device;
        Hook<decltype(IDirect3DDevice9Vtbl::SetVertexShaderConstantF)> set_vertex_shader_constant_f;
        Hook<decltype(IDirect3DDevice9Vtbl::SetTransform)> set_transform;
        Hook<decltype(IDirect3DDevice9Vtbl::Present)> present;
        Hook<decltype(IDirect3DDevice9Vtbl::CreateVertexShader)> create_vertex_shader;
        Hook<decltype(IDirect3DDevice9Vtbl::GetVertexShader)> get_vertex_shader;
        Hook<decltype(IDirect3DDevice9Vtbl::SetVertexShader)> set_vertex_shader;

        // RBR functions
        Hook<decltype(&rbr::render)> render;

        // HedgeHog functions
        Hook<decltype(&rbr::hedgehog_render)> hedgehog_render;
        Hook<decltype(&rbr::render_cube_map)> render_cube_map;
        Hook<decltype(&rbr::render_car_shadow)> render_car_shadow;
    }

    struct nk_context* nk_context;
}
