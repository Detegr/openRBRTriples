#pragma once

#include "Util.hpp"

#include <cstdint>
#include <d3d9.h>

namespace rbr {
    enum GameMode : uint32_t {
        Driving = 1,
        Pause = 2,
        MainMenu = 3,
        Blackout = 4,
        Loading = 5,
        Exiting = 6,
        Quit = 7,
        Replay = 8,
        End = 9,
        PreStage = 10,
        Starting = 12,
    };

    uintptr_t get_address(uintptr_t target);
    uintptr_t get_hedgehog_address(uintptr_t);

    uintptr_t get_wndproc_addr();
    uintptr_t get_render_function_addr();

    GameMode get_game_mode();
    bool is_on_btb_stage();
    bool is_loading_btb_stage();
    bool is_rendering();
    bool is_using_cockpit_camera();
    bool is_rendering_cube_map();
    uint32_t get_current_stage_id();

    float* update_current_camera_fov(uintptr_t p);
    bool update_current_horizon_adjustment();

    // Hookable functions
    void __fastcall render(void* p);
    void __fastcall hedgehog_render(void* world, void* edx);
    void __attribute__((regparm(1))) render_cube_map(void* world);
}

namespace rbr_rx {
    constexpr uintptr_t DEVICE_VTABLE_OFFSET = 0x4f56c;
    constexpr uintptr_t TRACK_STATUS_OFFSET = 0x608d0;
    bool is_loaded();
}

namespace rbrhud {
    bool is_loaded();
}
