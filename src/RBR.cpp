#include "RBR.hpp"
#include "Dx.hpp"
#include "Globals.hpp"
#include "UI.hpp"
#include "Util.hpp"

#include <numeric>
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

    // Pointer to the HedgeHog3D culling function
    using CullFn = void(__stdcall*)(void* vismgr, uint32_t slot);
    static CullFn cull = nullptr;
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
    static uintptr_t HEDGEHOG_CULL_FUNCTION_ADDR = 0x10062dd0;
    static uintptr_t HEDGEHOG_RENDER_ADDR = 0x100674e0;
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

    bool is_on_btb_stage()
    {
        return g::btb_track_status_ptr && *g::btb_track_status_ptr == 1;
    }

    bool is_loading_btb_stage()
    {
        return is_on_btb_stage() && g::game_mode == GameMode::Loading;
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

    // Read camera FoV from the currently selected RBR camera
    // and recreate the projection matrix with the correct FoV
    float* update_current_camera_fov(uintptr_t p)
    {
        float* original_fov_ptr;
        float* current_fov_ptr = reinterpret_cast<float*>(p + 0x70 + 0x2c0);
        float* z_near_ptr = reinterpret_cast<float*>(p + 0x70 + 0x290);

        // The 3 cameras (bumper, bonnet, internal) whose FoV can be set via Pacenote plugin
        // The FoV is read from these values by the game, and written into `current_fov_ptr` in memory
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
                original_fov_ptr = current_fov_ptr;
        }

        if (*original_fov_ptr == 0.0) {
            return original_fov_ptr;
        }

        float original_fov_ptr_value = *original_fov_ptr;

        // This has to be done to make the FoV value correct for glm::perspectiveFovLH
        // It is always 4/3 even if the current resolution has a different aspect ratio
        float original_fov = *original_fov_ptr / (4.0f / 3.0f);
        float fov = glm::radians(original_fov);

        // Z-near at 0 breaks Z-buffer (and does not make sense anyway), so force it non-zero
        *z_near_ptr = std::max(0.01f, *z_near_ptr);

        if (g::game_mode == GameMode::MainMenu) [[unlikely]] {
            // Fix the main menu FoV to make it look good
            fov = 0.4f;
        }

        // Re-calculate the correct angle for the new FoV for the side views
        for (size_t i = 0; i < g::cfg.cameras.size(); ++i) {
            if (!g::cfg.cameras[i].has_value()) {
                continue;
            }

            const auto znear = *z_near_ptr;
            const auto aspect = static_cast<float>(g::cfg.cameras[Primary]->w()) / static_cast<float>(g::cfg.cameras[Primary]->h());

            const float top = glm::tan(0.5f * fov) * znear;
            const float bottom = -top;
            const float half_width = top * aspect;
            const float width = half_width * 2;
            float right = half_width;
            float left = -half_width;

            if (i == RenderTarget::Right) {
                left += static_cast<float>(g::cfg.cameras[i]->fov_adjustment) * width;
            }
            if (i == RenderTarget::Left) {
                right += static_cast<float>(g::cfg.cameras[i]->fov_adjustment) * width;
            }

            const auto yoffs = znear * (g::cfg.horizon_adjustment.value_or(0.0f) + static_cast<float>(g::cfg.cameras[i]->horizon_adjustment));
            g::projection_matrix[i] = glm::frustumLH_ZO(left, right, bottom + yoffs, top + yoffs, znear, 10000.0f);

            if (i != RenderTarget::Primary) {
                g::calculated_screen_angle[i] = 2.0f * std::atan(std::tan(fov / 2.0f) * aspect);
            }
        }

        return original_fov_ptr;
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

        if (!g::cull) {
            g::cull = reinterpret_cast<g::CullFn>(get_hedgehog_address(HEDGEHOG_CULL_FUNCTION_ADDR));
        }

        if (!g::hooks::hedgehog_render.call) {
            g::hooks::hedgehog_render = Hook(*reinterpret_cast<decltype(hedgehog_render)*>(get_hedgehog_address(HEDGEHOG_RENDER_ADDR)), hedgehog_render);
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

        if (g::previous_game_mode != g::game_mode && (g::game_mode == GameMode::PreStage || g::game_mode == GameMode::Pause)) {
            g::cfg.horizon_adjustment = std::nullopt;
        }

        bool camera_changed = false;
        if (g::current_camera_id != *g::camera_type_ptr) {
            g::current_camera_id = *g::camera_type_ptr;
            camera_changed = true;
        }

        if (g::current_stage_id != *g::stage_id_ptr) {
            g::current_stage_id = *g::stage_id_ptr;
            g::cfg.horizon_adjustment = std::nullopt;
        }

        auto should_draw = *reinterpret_cast<uint32_t*>(ptr + 0x720) == 0;
        if (should_draw && (g::game_mode == GameMode::MainMenu || g::game_mode == GameMode::Driving || g::game_mode == GameMode::Replay || g::game_mode == GameMode::Pause || g::game_mode == GameMode::PreStage)) {
            g::current_fov_ptr = update_current_camera_fov(ptr);
            if (g::current_fov_ptr && g::game_mode == GameMode::Driving) {
                ui::draw();
                ui::tick();
            }

            if (g::game_mode == GameMode::Driving && g::car_id_ptr && (!g::cfg.horizon_adjustment.has_value() || camera_changed)) {
                g::cfg.horizon_adjustment = Config::load_horizon_adjustment(*g::car_id_ptr, g::current_camera_id);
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

    static void cull_current_screen(void* p)
    {
        if (!g::cull)
            return;

        uint8_t* w = reinterpret_cast<uint8_t*>(p);

        if (*(w + 0x3c8) == 0)
            return; // culling disabled
        void* vismgr = *reinterpret_cast<void**>(w + 0x3a0);
        if (!vismgr)
            return;

        uint32_t cam_idx = *reinterpret_cast<uint32_t*>(w + 0x160);
        if (cam_idx < 2)
            cam_idx = 1;
        auto* cam = (*reinterpret_cast<uint8_t***>(w + 0x178))[cam_idx];

        const glm::mat4 m = g::projection_matrix[g::current_render_target.value_or(RenderTarget::Primary)] * dx::get_rotation_matrix();

        struct Plane {
            float a, b, c, d;
        };
        const auto plane_from_row = [](const glm::mat4& M, int row, float sign) {
            return Plane {
                M[0][3] + sign * M[0][row],
                M[1][3] + sign * M[1][row],
                M[2][3] + sign * M[2][row],
                M[3][3] + sign * M[3][row],
            };
        };

        const Plane off { 0, 0, 0, 1 };
        *reinterpret_cast<Plane*>(cam + 0x188) = plane_from_row(m, 0, 1.0f); // left
        *reinterpret_cast<Plane*>(cam + 0x198) = plane_from_row(m, 0, -1.0f); // right
        *reinterpret_cast<Plane*>(cam + 0x1a8) = plane_from_row(m, 1, -1.0f); // top
        *reinterpret_cast<Plane*>(cam + 0x1b8) = plane_from_row(m, 1, 1.0f); // bottom
        *reinterpret_cast<Plane*>(cam + 0x1c8) = off; // far
        *reinterpret_cast<Plane*>(cam + 0x1d8) = Plane { m[0][2], m[1][2], m[2][2], m[3][2] }; // near

        using CamSlot6Fn = void(__thiscall*)(void* cam);
        (*reinterpret_cast<CamSlot6Fn**>(cam))[6](cam); // convert planes to world space

        // 3. Copy count + 6 planes to the visibility manager, then cull
        std::memcpy(*reinterpret_cast<void**>(vismgr), cam + 0x1e8, 100);

        g::cull(vismgr, 0);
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

        for (const auto& [i, c] : enumerate(g::cfg.cameras)) {
            if (!c.has_value()) {
                continue;
            }

            if (g::cfg.side_monitors_half_hz && i == render_target_to_skip) {
                if (!g::cfg.side_monitors_half_hz_btb_only || (g::cfg.side_monitors_half_hz_btb_only && rbr::is_on_btb_stage())) {
                    continue;
                }
            }

            dx::set_render_target(static_cast<RenderTarget>(i));
            g::hooks::render.call(p);
        };

        render_target_to_skip = (render_target_to_skip == RenderTarget::Right) ? RenderTarget::Left : RenderTarget::Right;
        dx::set_render_target(RenderTarget::Primary, false);
        g::is_rendering = false;
    }

    void __fastcall hedgehog_render(void* world, void* edx)
    {
        (void)edx;
        cull_current_screen(world);
        g::hooks::hedgehog_render.call(world, edx);
    }
}

namespace rbr_rx {
    bool is_loaded()
    {
        return reinterpret_cast<uintptr_t>(g::btb_track_status_ptr) != TRACK_STATUS_OFFSET;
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
