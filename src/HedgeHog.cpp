#include "Dx.hpp"
#include "Globals.hpp"
#include "HedgeHog.hpp"
#include "RBR.hpp"

#include <glm/gtc/matrix_access.hpp>

namespace g {
    using CullFn = void(__stdcall*)(void* vismgr, uint32_t slot);
    static CullFn cull = nullptr;
}

namespace hedgehog {
    CHH_CameraFreeFly* get_cull_camera(CHH_World* world)
    {
        if (!world->culling_enabled || !world->visibility_manager)
            return nullptr;

        // HedgeHog culls with either camera 0 or 1
        const auto camera_idx = std::max<uint32_t>(world->active_camera, 1);
        return world->cameras_begin[camera_idx];
    }

    Plane plane_from_rows(const M4& m, int row, float sign)
    {
        return glm::row(m, 3) + sign * glm::row(m, row);
    }

    // Writes the view planes of one screen (clip = proj * rot) and lets HedgeHog
    // convert them to world space
    const PlaneSet& make_world_planes(CHH_CameraFreeFly* cam, const M4& m)
    {
        constexpr Plane inside { 0.0f, 0.0f, 0.0f, 1.0f };

        Plane* p = cam->view_planes.set.planes;
        p[0] = plane_from_rows(m, 0, +1.0f); // left
        p[1] = plane_from_rows(m, 0, -1.0f); // right
        p[2] = plane_from_rows(m, 1, -1.0f); // top
        p[3] = plane_from_rows(m, 1, +1.0f); // bottom
        p[4] = inside; // far
        p[5] = glm::row(m, 2); // near

        cam->vtbl->to_world_space(cam);
        return cam->world_planes.set;
    }

    M4 clip_matrix(RenderTarget screen)
    {
        return g::projection_matrix[screen] * dx::get_rotation_matrix();
    }

    // One cull for the screen that HedgeHog draws now
    void cull_current_screen(void* p)
    {
        if (!g::cull) {
            constexpr uintptr_t HEDGEHOG_CULL_FUNCTION_ADDR = 0x10062dd0;
            g::cull = reinterpret_cast<g::CullFn>(rbr::get_hedgehog_address(HEDGEHOG_CULL_FUNCTION_ADDR));
        }

        auto* world = static_cast<CHH_World*>(p);
        if (auto cam = get_cull_camera(world); cam) {
            make_world_planes(cam, clip_matrix(g::current_render_target.value_or(RenderTarget::Primary)));
            world->visibility_manager->data->main_view_planes = cam->world_planes;
            g::cull(world->visibility_manager, 0);
        }
    }

}
