#pragma once

#include "Globals.hpp"
#include "RenderTarget.hpp"
#include "UI.hpp"
#include <d3d9.h>
#include <vector>

namespace dx {
    constexpr auto D3DTS_VIEW_LEFT = D3DTS_WORLDMATRIX(10);
    constexpr auto D3DTS_PROJECTION_LEFT = D3DTS_WORLDMATRIX(11);
    constexpr auto D3DTS_VIEW_RIGHT = D3DTS_WORLDMATRIX(12);
    constexpr auto D3DTS_PROJECTION_RIGHT = D3DTS_WORLDMATRIX(13);

    constexpr RenderTarget screen_targets[] = { RenderTarget::Primary, RenderTarget::Left, RenderTarget::Right };
    inline std::vector<RenderTarget> multiview_targets;
    inline bool is_using_multiview_rendering() { return g::cfg.multiview_rendering && multiview_targets.size() > 1; }
    uint32_t multiview_layer(RenderTarget tgt);
    bool add_vertex_shader(IDirect3DVertexShader9* shader);
    void set_render_target(RenderTarget tgt, bool clear = true);
    M4 get_rotation_matrix(RenderTarget tgt);

    // Projection the screen is rendered with: g::projection_matrix, with depth reversed when g::reverse_z is set
    M4 get_render_projection(RenderTarget tgt);

    // Hooked functions
    HRESULT __stdcall CreateVertexShader(IDirect3DDevice9* This, const DWORD* pFunction, IDirect3DVertexShader9** ppShader);
    HRESULT __stdcall Present(IDirect3DDevice9* This, const RECT* pSourceRect, const RECT* pDestRect, HWND hDestWindowOverride, const RGNDATA* pDirtyRegion);
    HRESULT __stdcall SetVertexShaderConstantF(IDirect3DDevice9* This, UINT StartRegister, const float* pConstantData, UINT Vector4fCount);
    HRESULT __stdcall SetTransform(IDirect3DDevice9* This, D3DTRANSFORMSTATETYPE State, const D3DMATRIX* pMatrix);
    HRESULT __stdcall BTB_SetRenderTarget(IDirect3DDevice9* This, DWORD RenderTargetIndex, IDirect3DSurface9* pRenderTarget);
    HRESULT __stdcall DrawPrimitive(IDirect3DDevice9* This, D3DPRIMITIVETYPE PrimitiveType, UINT StartVertex, UINT PrimitiveCount);
    HRESULT __stdcall DrawIndexedPrimitive(IDirect3DDevice9* This, D3DPRIMITIVETYPE PrimitiveType, INT BaseVertexIndex, UINT MinVertexIndex, UINT NumVertices, UINT startIndex, UINT primCount);
    HRESULT __stdcall CreateDevice(IDirect3D9* This, UINT Adapter, D3DDEVTYPE DeviceType, HWND hFocusWindow, DWORD BehaviorFlags, D3DPRESENT_PARAMETERS* pPresentationParameters, IDirect3DDevice9** ppReturnedDeviceInterface);
    IDirect3D9* __stdcall Direct3DCreate9(UINT SDKVersion);
    LRESULT CALLBACK wndproc(HWND hWindow, UINT uMsg, WPARAM wParam, LPARAM lParam);
}
