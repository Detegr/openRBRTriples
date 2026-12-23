#include "RBR.hpp"
#include "Dx.hpp"
#include "Globals.hpp"
#include "HedgeHog.hpp"
#include "UI.hpp"
#include "Util.hpp"

#include <numeric>
#include <optional>
#include <ranges>

// Compilation unit global variables
namespace g {
    static uint32_t* camera_type_ptr;
    static uint32_t* car_id_ptr;
    static uint32_t* stage_id_ptr;

    static rbr::GameMode game_mode;
    static rbr::GameMode previous_game_mode;
    static uint32_t current_stage_id;
    static uint32_t current_camera_id;
    static bool is_rendering;
    static bool skip_cube_map;
    static bool is_rendering_cube_map;
    static bool is_rendering_car_shadow;
}

namespace rbr {
    static uintptr_t get_base_address()
    {
        // If ASLR is enabled, the base address is randomized
        static uintptr_t addr;
        addr = reinterpret_cast<uintptr_t>(GetModuleHandle(nullptr));
        if (!addr) {
            dbg("Could not retrieve RBR base address, this may be bad.");
        }
        return addr;
    }

    static uintptr_t get_hedgehog_base_address()
    {
        // If ASLR is enabled, the base address is randomized
        static uintptr_t addr;
        addr = reinterpret_cast<uintptr_t>(GetModuleHandle("HedgeHog3D.dll"));
        if (!addr) {
            dbg("Could not retrieve RBR base address, this may be bad.");
        }
        return addr;
    }

    uintptr_t get_address(uintptr_t target)
    {
        constexpr uintptr_t RBR_ABSOLUTE_LOAD_ADDR = 0x400000;
        return get_base_address() + target - RBR_ABSOLUTE_LOAD_ADDR;
    }

    uintptr_t get_hedgehog_address(uintptr_t target)
    {
        constexpr uintptr_t HEDGEHOG_ABSOLUTE_LOAD_ADDR = 0x10000000;
        return get_hedgehog_base_address() + target - HEDGEHOG_ABSOLUTE_LOAD_ADDR;
    }

    static uintptr_t WNDPROC_ADDR = get_address(0x447AB0);
    static uintptr_t RENDER_FUNCTION_ADDR = get_address(0x47E1E0);
    static uintptr_t CAR_INFO_ADDR = get_address(0x165FC68);
    static uintptr_t HEDGEHOG_RENDER_ADDR = 0x100674e0;
    static uintptr_t RENDER_CUBE_MAP_ADDR = 0x10069cf0;
    static uintptr_t RENDER_CAR_SHADOW_ADDR = 0x10068a40;
    static uintptr_t* GAME_MODE_EXT_2_PTR = reinterpret_cast<uintptr_t*>(get_address(0x007EA678));

    using ChangeCameraFn = void(__thiscall*)(void* p, int cameraType, uint32_t a);
    using PrepareCameraFn = void(__thiscall*)(void* This, float a);
    using SomeFn = void(__thiscall*)(void* This);
    using PostPrepareCameraFn = void(__thiscall*)(void* This, float a);
    static PrepareCameraFn apply_camera_position = reinterpret_cast<PrepareCameraFn>(get_address(0x4825B0));
    static PrepareCameraFn apply_camera_fov = reinterpret_cast<PrepareCameraFn>(get_address(0x4BF690));
    static PostPrepareCameraFn post_prepare_camera = reinterpret_cast<PostPrepareCameraFn>(get_address(0x487320));

    uintptr_t get_wndproc_addr()
    {
        return WNDPROC_ADDR;
    }

    uintptr_t get_render_function_addr()
    {
        return RENDER_FUNCTION_ADDR;
    }

    GameMode get_game_mode()
    {
        return g::game_mode;
    }

    bool is_rendering_cube_map()
    {
        return g::is_rendering_cube_map;
    }

    void __attribute__((regparm(1))) render_cube_map(void* world)
    {
        if (g::skip_cube_map) {
            return;
        }

        g::is_rendering_cube_map = true;
        g::hooks::render_cube_map.call(world);
        g::is_rendering_cube_map = false;
    }

    bool is_rendering_car_shadow()
    {
        return g::is_rendering_car_shadow;
    }

    void __attribute__((regparm(1))) render_car_shadow(void* world)
    {
        g::is_rendering_car_shadow = true;
        g::hooks::render_car_shadow.call(world);
        g::is_rendering_car_shadow = false;
    }

    bool is_rendering()
    {
        return g::is_rendering;
    }

    bool is_using_cockpit_camera()
    {
        if (!g::camera_type_ptr) {
            return false;
        }

        const auto camera = *g::camera_type_ptr;
        return (camera >= 3) && (camera <= 6);
    }

    static bool is_using_cfh_camera()
    {
        if (!g::camera_type_ptr) {
            return false;
        }
        return *g::camera_type_ptr == 13;
    }

    uint32_t get_current_stage_id()
    {
        return g::current_stage_id;
    }

    static uintptr_t get_camera_info_ptr()
    {
        uintptr_t cameraData = *reinterpret_cast<uintptr_t*>(*reinterpret_cast<uintptr_t*>(CAR_INFO_ADDR) + 0x758);
        return *reinterpret_cast<uintptr_t*>(cameraData + 0x10);
    }

    static void write_byte(uint8_t* address, uint8_t newValue)
    {
        DWORD oldProtect;

        // Change memory protection to allow writing
        if (VirtualProtect(address, sizeof(BYTE), PAGE_EXECUTE_READWRITE, &oldProtect)) {
            *address = newValue; // Modify the byte
            // Restore the original protection
            VirtualProtect(address, sizeof(BYTE), oldProtect, &oldProtect);
        } else {
            std::cerr << "Failed to change memory protection." << std::endl;
        }
    }

    static void rebuild_projection(RenderTarget rt, float znear, std::optional<double> eye_distance_override)
    {
        // Builds the projection of one screen from the screen setup and the per-screen adjustments.

        if (rt > Right || !g::cfg.cameras[rt].has_value() || znear <= 0.0f) {
            return;
        }

        const auto& cam = *g::cfg.cameras[rt];
        const auto& primary = *g::cfg.cameras[Primary];

        const auto& setup = g::cfg.screen_setup;
        const float E = static_cast<float>(eye_distance_override.value_or(setup.eye_distance));
        const float W = static_cast<float>(setup.monitor_width);
        const float H = W * static_cast<float>(primary.h()) / static_cast<float>(primary.w());

        float theta = 0.0f;
        if (rt == Left) {
            theta = -glm::radians(static_cast<float>(setup.side_angle));
        } else if (rt == Right) {
            theta = glm::radians(static_cast<float>(setup.side_angle));
        }

        const float st = std::sin(theta);
        const float ct = std::cos(theta);

        // Screen edge positions in world space (side screens hinged on the center screen edges)
        float x_left_w, x_right_w, z_left_w, z_right_w;
        if (rt == Primary) {
            x_left_w = -W / 2.0f;
            z_left_w = E;
            x_right_w = W / 2.0f;
            z_right_w = E;
        } else if (rt == Left) {
            x_right_w = -W / 2.0f;
            z_right_w = E;
            x_left_w = -W / 2.0f - W * ct;
            z_left_w = E + W * st;
        } else {
            x_left_w = W / 2.0f;
            z_left_w = E;
            x_right_w = W / 2.0f + W * ct;
            z_right_w = E - W * st;
        }

        // The geometry can't be projected if a screen edge is at or behind the eye in the view direction of the screen
        const auto depth = [&](float x, float z) { return x * st + z * ct; };
        if (depth(x_left_w, z_left_w) <= 0.0f || depth(x_right_w, z_right_w) <= 0.0f) {
            return;
        }

        // Angles of the screen edges relative to the rotated view direction
        const float rel_left = std::atan2(x_left_w, z_left_w) - theta;
        const float rel_right = std::atan2(x_right_w, z_right_w) - theta;

        // glm::frustumLH_ZO takes the edges mirrored
        float l = -std::tan(rel_right) * znear;
        float r = -std::tan(rel_left) * znear;

        // The vertical extent comes from the distance between the eye and the screen plane
        float d_perp = E;
        if (rt != Primary) {
            const float sr = std::abs(theta);
            d_perp = W / 2.0f * std::sin(sr) + E * std::cos(sr);
        }
        float t = (H / 2.0f) / d_perp * znear;
        float b = -t;

        // Bezel correction: shift in the screen plane (mm -> frustum units)
        const float dl = static_cast<float>(cam.bezel_x) / W * (r - l);
        const float db = static_cast<float>(cam.bezel_y) / H * (t - b);
        l += dl;
        r += dl;
        b += db;
        t += db;

        // Scale the horizon offset with the frustum height so it shifts every screen equally.
        const auto yoffs = znear * g::cfg.horizon_adjustment.value_or(0.0f) * (E / d_perp);
        b += yoffs;
        t += yoffs;

        g::projection_matrix[rt] = glm::frustumLH_ZO(l, r, b, t, znear, 10000.0f);
    }

    static void update_projections(uintptr_t p)
    {
        const auto* render_fov_ptr = reinterpret_cast<const float*>(p + 0x70 + 0x2c0);
        const float* original_fov_ptr;
        float* z_near_ptr = reinterpret_cast<float*>(p + 0x70 + 0x290);

        // Pacenote can set the FoV of the bumper, bonnet and internal cameras.
        switch (*g::camera_type_ptr) {
            case 3:
                original_fov_ptr = reinterpret_cast<float*>(get_camera_info_ptr() + 0x348);
                break;

            case 4:
                original_fov_ptr = reinterpret_cast<float*>(get_camera_info_ptr() + 0x380);
                break;

            case 5:
                original_fov_ptr = reinterpret_cast<float*>(get_camera_info_ptr() + 0x3b8);
                break;

            default:
                original_fov_ptr = render_fov_ptr;
        }

        const bool pre_stage = g::game_mode == GameMode::PreStage;
        if (!pre_stage && *original_fov_ptr == 0.0f) {
            return;
        }

        // Z-near at 0 breaks Z-buffer (and does not make sense anyway), so force it non-zero
        *z_near_ptr = std::max(0.01f, *z_near_ptr);

        if (g::cfg.needs_legacy_conversion && g::game_mode == GameMode::Driving) [[unlikely]] {
            // The game FoV is always relative to 4:3, regardless of the resolution
            g::cfg.convert_from_legacy_fov(glm::radians(*original_fov_ptr / (4.0f / 3.0f)));
            if (g::cfg.write("Plugins\\openRBRTriples.toml")) {
                g::saved_cfg = g::cfg;
            } else {
                dbg("Could not save the converted openRBRTriples.toml");
            }
        }

        std::optional<double> eye_distance_override;
        if (pre_stage || is_using_cfh_camera()) {
            // Use the game camera's FoV as a minimum
            const auto& primary = *g::cfg.cameras[Primary];
            const auto& setup = g::cfg.screen_setup;
            const double aspect = static_cast<double>(primary.w()) / primary.h();
            const auto vertical_fov = glm::radians(*render_fov_ptr / (4.0f / 3.0f));
            const auto camera_setup = ScreenSetup::from_fov(setup.monitor_width, aspect, vertical_fov);
            eye_distance_override = std::min(setup.eye_distance, camera_setup.eye_distance);
        } else if (g::game_mode != GameMode::MainMenu && *g::camera_type_ptr == g::current_camera_id) {
            // The car specific value belongs to the camera it was loaded for, not to e.g. replay cameras
            eye_distance_override = g::cfg.car_eye_distance;
        }

        // Rebuilt every frame so that all adjustments apply immediately
        for (size_t i = 0; i < g::cfg.cameras.size(); ++i) {
            rebuild_projection(static_cast<RenderTarget>(i), *z_near_ptr, eye_distance_override);
        }
    }

    static void write_bytes(uint8_t* address, uint8_t* data, int length)
    {
        DWORD oldProtect;

        // Change memory protection to allow writing
        if (VirtualProtect(address, length, PAGE_EXECUTE_READWRITE, &oldProtect)) {
            std::memcpy(address, data, length);
            // Restore the original protection
            VirtualProtect(address, length, oldProtect, &oldProtect);
        } else {
            std::cerr << "Failed to change memory protection." << std::endl;
        }
    }

    static bool init_or_update_game_data(uintptr_t ptr)
    {
        static bool window_resized = false;
        if (!window_resized) [[unlikely]] {
            D3DPRESENT_PARAMETERS params;
            g::swapchain->GetPresentParameters(&params);
            const auto valid_cameras = g::cfg.cameras | std::views::filter([](const auto& cam) { return cam.has_value(); }) | std::ranges::to<std::vector>();
            const auto xmin = (*std::min_element(valid_cameras.cbegin(), valid_cameras.cend(), [](const auto& a, const auto& b) { return a->x() < b->x(); }))->x();
            SetWindowPos(g::main_window, HWND_TOP, xmin, 0, params.BackBufferWidth, params.BackBufferHeight, SWP_NOREPOSITION | SWP_FRAMECHANGED);
            window_resized = true;
        }

        if (!g::hooks::hedgehog_render.call) {
            g::hooks::hedgehog_render = Hook(*reinterpret_cast<decltype(hedgehog_render)*>(get_hedgehog_address(HEDGEHOG_RENDER_ADDR)), hedgehog_render);
            g::hooks::render_cube_map = Hook(reinterpret_cast<decltype(render_cube_map)*>(get_hedgehog_address(RENDER_CUBE_MAP_ADDR)), &render_cube_map);
            g::hooks::render_car_shadow = Hook(reinterpret_cast<decltype(render_car_shadow)*>(get_hedgehog_address(RENDER_CAR_SHADOW_ADDR)), &render_car_shadow);
        }

        static bool fenceFixApplied = false;
        if (!fenceFixApplied) {
            // Apply (at most once) a patch that makes a point-in-frustum check that makes fences
            // not disppear at high FoVs.
            uint8_t patched_bytes[] { 0xB8, 0x01, 0x00, 0x00, 0x00, 0xC2, 0x08, 0x00 };
            write_bytes((uint8_t*)get_address(0x4bf9d0), patched_bytes, sizeof(patched_bytes));
            fenceFixApplied = true;
        }

        auto game_mode = *reinterpret_cast<GameMode*>(ptr + 0x728);
        if (game_mode != g::game_mode) [[unlikely]] {
            g::previous_game_mode = g::game_mode;
            g::game_mode = game_mode;
        }

        if (!g::camera_type_ptr) [[unlikely]] {
            g::camera_type_ptr = reinterpret_cast<uint32_t*>(get_camera_info_ptr());
        }

        if (!g::stage_id_ptr) [[unlikely]] {
            const auto game_mode_ext_2 = *reinterpret_cast<uintptr_t*>(*GAME_MODE_EXT_2_PTR + 0x70);
            g::car_id_ptr = reinterpret_cast<uint32_t*>(game_mode_ext_2 + 0x1C);
            g::stage_id_ptr = reinterpret_cast<uint32_t*>(game_mode_ext_2 + 0x20);
        }

        if (g::previous_game_mode != g::game_mode && g::game_mode == GameMode::PreStage) {
            g::cfg.horizon_adjustment = std::nullopt;
            g::cfg.car_eye_distance = std::nullopt;
        }

        if (g::current_stage_id != *g::stage_id_ptr) {
            g::current_stage_id = *g::stage_id_ptr;
            g::cfg.horizon_adjustment = std::nullopt;
            g::cfg.car_eye_distance = std::nullopt;
        }

        auto should_draw = *reinterpret_cast<uint32_t*>(ptr + 0x720) == 0;
        if (should_draw && (g::game_mode == GameMode::MainMenu || g::game_mode == GameMode::Driving || g::game_mode == GameMode::Replay || g::game_mode == GameMode::Pause || g::game_mode == GameMode::PreStage)) {
            if (g::game_mode == GameMode::Driving && g::car_id_ptr) {
                const auto camera_id = *g::camera_type_ptr;
                if (!g::cfg.horizon_adjustment.has_value() || g::current_camera_id != camera_id) {
                    g::cfg.horizon_adjustment = Config::load_horizon_adjustment(*g::car_id_ptr, camera_id);
                    g::cfg.car_eye_distance = Config::load_car_eye_distance(*g::car_id_ptr, camera_id);
                    g::current_camera_id = camera_id;
                }
            }

            update_projections(ptr);
            if (g::game_mode == GameMode::Driving) {
                ui::draw();
                ui::tick();
            }
        }

        return should_draw;
    }

    bool update_current_horizon_adjustment()
    {
        if (!g::car_id_ptr || !g::camera_type_ptr || !g::cfg.horizon_adjustment) {
            return false;
        }

        return Config::insert_or_update_horizon_adjustment(*g::car_id_ptr, *g::camera_type_ptr, g::cfg.horizon_adjustment.value());
    }

    bool current_camera_has_car_settings()
    {
        return g::camera_type_ptr && Config::camera_id_to_personal_ini_camera_name(*g::camera_type_ptr).has_value();
    }

    bool update_current_car_eye_distance()
    {
        if (!g::car_id_ptr || !g::camera_type_ptr) {
            return false;
        }

        return Config::update_car_eye_distance(*g::car_id_ptr, *g::camera_type_ptr, g::cfg.car_eye_distance);
    }

    // RBR 3D scene draw function is rerouted here
    void __fastcall render(void* p)
    {
        auto do_rendering = init_or_update_game_data(reinterpret_cast<uintptr_t>(p));

        if (!do_rendering) [[unlikely]] {
            return;
        }

        static RenderTarget render_target_to_skip = RenderTarget::Left;

        g::is_rendering = true;
        g::skip_cube_map = false;

        if (dx::is_using_multiview_rendering()) {
            dx::set_render_target(RenderTarget::Primary, true);
            g::hooks::render.call(p);
        } else {
            for (const auto& [i, c] : enumerate(g::cfg.cameras)) {
                if (!c.has_value()) {
                    continue;
                }

                if (g::cfg.side_monitors_half_hz && i == render_target_to_skip) {
                    continue;
                }

                dx::set_render_target(static_cast<RenderTarget>(i));
                g::hooks::render.call(p);
                g::skip_cube_map = true; // Render once per frame
            };
        }

        render_target_to_skip = (render_target_to_skip == RenderTarget::Right) ? RenderTarget::Left : RenderTarget::Right;
        dx::set_render_target(RenderTarget::UI, true);
        g::is_rendering = false;
    }

    void __fastcall hedgehog_render(void* world, void* edx)
    {
        (void)edx;
        if (dx::is_using_multiview_rendering()) {
            hedgehog::cull_all_screens(world);
        } else {
            hedgehog::cull_current_screen(world);
        }
        g::hooks::hedgehog_render.call(world, edx);
    }
}

namespace rbrhud {
    bool is_loaded()
    {
        static bool tried_to_obtain;
        static bool is_loaded;

        if (!tried_to_obtain) {
            auto handle = GetModuleHandle("Plugins\\RBRHUD.dll");
            is_loaded = (handle != nullptr);
        }
        return is_loaded;
    }
}
