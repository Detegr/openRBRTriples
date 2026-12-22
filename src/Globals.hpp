#pragma once

#include "API.hpp"
#include "Config.hpp"
#include "D3D.hpp"
#include "Hook.hpp"
#include "RBR.hpp"
#include "RenderTarget.hpp"
#include <d3d9_extensions.h>

#include <optional>

// Forward declarations

class IPlugin;
class IRBRGame;
class Menu;
class VRInterface;

// Global variables
// A lot of the work done by the plugin is done in DirectX hooks
// There is no way to pass variables into the hooks, so the code is using a lot of globals
// None of these are thread safe and should not be treated as such

namespace g {
    // Pointer to the plugin
    extern IPlugin* openrbrtriples;

    // Pointer to IRBRGame object, from the RBR plugin system
    extern IRBRGame* game;

    // Window handle to the main window
    extern HWND main_window;

    // Currently selected menu, if any
    extern Menu* menu;

    // openRBRTriples config. Contains all local modifications
    extern Config cfg;

    // openRBRTriples config. has the information that's saved on the disk.
    extern Config saved_cfg;

    // Pointer to hooked D3D device. Used for everything graphics related.
    extern IDirect3DDevice9* d3d_dev;

    // Custom functions over the D3D9 device implemented in DXVK
    extern IDirect3DExtensions9* d3d_dxvk;

    // Current render target, if any
    extern std::optional<RenderTarget> current_render_target;

    // Custom projection matrix used by the plugin
    extern M4 projection_matrix[3];

    // RBRHUD renders the 3D world with a reverse-Z depth buffer, see the SET_REVERSE_Z API operation
    extern bool reverse_z;

    // Sub-pixel offset of the screen projections, in pixels of each screen (x right, y down), set by RBRHUD through
    // SET_PROJECTION_JITTER for temporal anti-aliasing. Zero when not in use.
    extern float projection_jitter[2];

    // Swapchain used to render all windows into one
    extern IDirect3DSwapChain9* swapchain;

    // The register after which we can supply extra data to the vertex shaders
    extern uint32_t base_shader_data_end_register;

    // Callback function set by RBRHUD for drawing the overlay objects on a wide surface
    extern OverlayCallbackFn overlay_callback;

    // Hooks to DirectX and RBR functions
    namespace hooks {
        // DirectX functions
        extern Hook<decltype(&Direct3DCreate9)> create;
        extern Hook<decltype(IDirect3D9Vtbl::CreateDevice)> create_device;
        extern Hook<decltype(IDirect3DDevice9Vtbl::SetVertexShaderConstantF)> set_vertex_shader_constant_f;
        extern Hook<decltype(IDirect3DDevice9Vtbl::SetTransform)> set_transform;
        extern Hook<decltype(IDirect3DDevice9Vtbl::Present)> present;
        extern Hook<decltype(IDirect3DDevice9Vtbl::CreateVertexShader)> create_vertex_shader;
        extern Hook<decltype(IDirect3DDevice9Vtbl::GetVertexShader)> get_vertex_shader;
        extern Hook<decltype(IDirect3DDevice9Vtbl::SetVertexShader)> set_vertex_shader;

        // RBR functions
        extern Hook<decltype(&rbr::render)> render;

        // HedgeHog functions
        extern Hook<decltype(&rbr::hedgehog_render)> hedgehog_render;
        extern Hook<decltype(&rbr::render_cube_map)> render_cube_map;
        extern Hook<decltype(&rbr::render_car_shadow)> render_car_shadow;
    }

    extern struct nk_context* nk_context;
}
