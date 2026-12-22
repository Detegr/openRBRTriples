#pragma once

#include "Config.hpp"
#include "Dx.hpp"
#include "Globals.hpp"
#include "IPlugin.h"
#include "openRBRTriples.hpp"
#include <MinHook.h>

BOOL APIENTRY DllMain(HANDLE hModule, DWORD ul_reason_for_call, LPVOID lpReserved)
{
    MH_Initialize();
    return TRUE;
}

extern "C" __declspec(dllexport) IPlugin* RBR_CreatePlugin(IRBRGame* game)
{
    if (!g::openrbrtriples) {
        g::openrbrtriples = new openRBRTriples(game);
    }
    return g::openrbrtriples;
}

enum ApiOperations : uint64_t {
    API_VERSION = 0x0,
    NOTIFY_VERTEX_SHADER = 0x1,
    GET_VIEW_INFO = 0x2,
    SET_REVERSE_Z = 0x40,
    SET_OVERLAY_CALLBACK = 0x80,
    SET_PROJECTION_JITTER = 0x100,
};

// One view rendered by the current draw
struct ViewInfo {
    uint32_t target; // RenderTarget of this view
    uint32_t width;
    uint32_t height;

    // Each is memcpy'd contents of a D3DMATRIX
    float projection[16];
    float view[16]; // Game view space -> screen transform
};

extern "C" __declspec(dllexport) int64_t openRBRTriples_Exec(ApiOperations ops, uint64_t value)
{
    if (ops & GET_VIEW_INFO) {
        // Value must be a pointer to an array of ViewInfo pointers.
        // With multiview rendering the array must have one entry per multiview layer, in layer order: center, left, right
        auto req = reinterpret_cast<ViewInfo**>(value);
        if (!req) [[unlikely]] {
            return -1;
        }

        if (!rbr::is_rendering() || rbr::is_rendering_cube_map() || !g::cfg.cameras[Primary].has_value()) [[unlikely]] {
            return -2;
        }

        const auto target = g::current_render_target.value_or(RenderTarget::Primary);
        if (!dx::is_using_multiview_rendering() && target > RenderTarget::Right) [[unlikely]] {
            return -3;
        }

        // All render targets are the size of the primary screen
        const auto& primary = *g::cfg.cameras[Primary];

        const auto fill = [&](ViewInfo* info, RenderTarget tgt) {
            info->target = static_cast<uint32_t>(tgt);
            info->width = static_cast<uint32_t>(primary.w());
            info->height = static_cast<uint32_t>(primary.h());

            const auto d3d_proj = d3d_from_m4(dx::get_render_projection(tgt));
            const auto d3d_view = d3d_from_m4(dx::get_rotation_matrix(tgt));

            memcpy(info->projection, &d3d_proj, sizeof(D3DMATRIX));
            memcpy(info->view, &d3d_view, sizeof(D3DMATRIX));
        };

        if (dx::is_using_multiview_rendering()) {
            const auto& views = dx::multiview_targets;
            for (size_t k = 0; k < views.size(); ++k) {
                fill(req[k], views[k]);
            }
            return static_cast<int64_t>(views.size());
        }

        fill(req[0], target);
        return 1;
    }

    if (ops == SET_REVERSE_Z) {
        g::reverse_z = value != 0;
        return 0;
    }

    if (ops == SET_PROJECTION_JITTER) {
        // Two floats packed into the value: the low 32 bits are the x offset, the high 32 bits the y offset,
        // in pixels of each screen (x right, y down). Zero turns the jitter off.
        const auto x = static_cast<uint32_t>(value & 0xFFFFFFFFu);
        const auto y = static_cast<uint32_t>(value >> 32);
        memcpy(&g::projection_jitter[0], &x, sizeof(float));
        memcpy(&g::projection_jitter[1], &y, sizeof(float));
        return 0;
    }

    if (ops == SET_OVERLAY_CALLBACK) {
        g::overlay_callback = reinterpret_cast<OverlayCallbackFn>(value);
        return 0;
    }

    dbg(std::format("Exec: {} {}", (uint64_t)ops, value));

    if (ops == API_VERSION) {
        return 6;
    }

    if (ops & NOTIFY_VERTEX_SHADER) {
        auto shader = reinterpret_cast<IDirect3DVertexShader9*>(value);
        if (!dx::add_vertex_shader(shader)) {
            return -1;
        }
    }

    return 0;
}
