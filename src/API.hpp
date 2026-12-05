#pragma once

#include "D3D.hpp"

struct OverlayFrame {
    IDirect3DDevice9* device;
    HWND window;
    uint32_t width;
    uint32_t height;
    RECT screens[3];
};

using OverlayCallbackFn = void(__cdecl*)(const OverlayFrame*);
