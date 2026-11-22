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
    uint8_t* btb_track_status_ptr;
    M4 projection_matrix[3];
    bool reverse_z;
    IDirect3DSwapChain9* swapchain;
    float* current_fov_ptr;
    uint32_t base_shader_data_end_register;

    namespace hooks {
        // DirectX functions
        Hook<decltype(&Direct3DCreate9)> create;
        Hook<decltype(IDirect3D9Vtbl::CreateDevice)> create_device;
        Hook<decltype(IDirect3DDevice9Vtbl::SetVertexShaderConstantF)> set_vertex_shader_constant_f;
        Hook<decltype(IDirect3DDevice9Vtbl::SetTransform)> set_transform;
        Hook<decltype(IDirect3DDevice9Vtbl::Present)> present;
        Hook<decltype(IDirect3DDevice9Vtbl::SetRenderTarget)> btb_set_render_target;
        Hook<decltype(IDirect3DDevice9Vtbl::DrawPrimitive)> draw_primitive;
        Hook<decltype(IDirect3DDevice9Vtbl::CreateVertexShader)> create_vertex_shader;
        Hook<decltype(IDirect3DDevice9Vtbl::GetVertexShader)> get_vertex_shader;
        Hook<decltype(IDirect3DDevice9Vtbl::SetVertexShader)> set_vertex_shader;

        // RBR functions
        Hook<decltype(&rbr::render)> render;

        // HedgeHog functions
        Hook<decltype(&rbr::hedgehog_render)> hedgehog_render;
        Hook<decltype(&rbr::render_cube_map)> render_cube_map;
    }

    struct nk_context* nk_context;
}
