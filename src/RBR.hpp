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
        AfterLoad = 13,
    };

    uintptr_t get_address(uintptr_t target);
    uintptr_t get_hedgehog_address(uintptr_t);

    uintptr_t get_wndproc_addr();
    uintptr_t get_render_function_addr();

    GameMode get_game_mode();
    bool is_rendering();
    bool is_using_cockpit_camera();
    bool is_rendering_cube_map();
    bool is_rendering_car_shadow();
    uint32_t get_current_stage_id();

    bool update_current_horizon_adjustment();
    bool current_camera_has_car_settings();
    bool update_current_car_eye_distance();

    // Hookable functions
    void __fastcall render(void* p);
    void __fastcall hedgehog_render(void* world, void* edx);
    void __attribute__((regparm(1))) render_cube_map(void* world);
    void __attribute__((regparm(1))) render_car_shadow(void* world);
}

namespace rbrhud {
    bool is_loaded();
}
