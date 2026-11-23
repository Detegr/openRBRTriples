#include "Dx.hpp"
#include "Globals.hpp"
#include "HedgeHog.hpp"
#include "RBR.hpp"

#include <glm/gtc/matrix_access.hpp>
#include <span>

namespace g {
    using CullFn = void(__stdcall*)(void* vismgr, uint32_t slot);
    static CullFn cull = nullptr;
}

namespace hedgehog {
    CHH_CameraFreeFly* get_cull_camera(CHH_World* world)
    {
        if (!world->culling_enabled || !world->visibility_manager)
            return nullptr;

        // Cull with the camera that is in use
        const auto camera_count = static_cast<uint32_t>(world->cameras_end - world->cameras_begin);
        if (world->active_camera >= camera_count)
            return nullptr;
        return world->cameras_begin[world->active_camera];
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
        const auto far_z = cam->far_z;
        const auto has_far = std::isfinite(far_z) && far_z > 0.0f;

        Plane* p = cam->view_planes.set.planes;
        p[0] = plane_from_rows(m, 0, +1.0f); // left
        p[1] = plane_from_rows(m, 0, -1.0f); // right
        p[2] = plane_from_rows(m, 1, -1.0f); // top
        p[3] = plane_from_rows(m, 1, +1.0f); // bottom
        p[4] = has_far ? Plane { 0.0f, 0.0f, 0.0f, far_z } - glm::row(m, 3) : inside; // far
        p[5] = glm::row(m, 2); // near

        cam->vtbl->to_world_space(cam);
        return cam->world_planes.set;
    }

    M4 clip_matrix(RenderTarget screen)
    {
        return g::projection_matrix[screen] * dx::get_rotation_matrix(screen);
    }

    static BoxTestResult box_test(const BoundingBox* box, const PlaneSet* set)
    {
        // Same as HedgeHog's box test at 0x100331c0

        const auto center = glm::make_vec3(box->center);
        const auto half_size = glm::make_vec3(box->half_size);
        const auto min = center - half_size;
        const auto max = center + half_size;

        auto result = BoxTestResult::Inside;
        for (const auto& plane : set->planes) {
            const auto normal = glm::vec3(plane);
            const auto negative = glm::lessThan(normal, glm::vec3(0.0f));

            // The box corners furthest along and against the plane normal
            const auto furthest = glm::mix(max, min, negative);
            const auto nearest = glm::mix(min, max, negative);

            if (glm::dot(normal, furthest) + plane.w < 0.0f) {
                return BoxTestResult::Outside;
            }
            if (glm::dot(normal, nearest) + plane.w <= 0.0f) {
                result = BoxTestResult::PartlyInside;
            }
        }

        return result;
    }

    static BoxTestResult box_test_multiple(const BoundingBox* box, const PlaneSet* sets, int count)
    {
        auto best = BoxTestResult::Outside;
        for (int i = 0; i < count && best != BoxTestResult::Inside; ++i)
            best = std::min<BoxTestResult>(best, box_test(box, &sets[i]));
        return static_cast<BoxTestResult>(best);
    }

    // Cull function that calls HedgeHog's box test for multiple planes and combines the results
    // Used to cull multiple different screen projections with one draw call (when multiview is enabled)
    void cull_union(VisibilityManager* visibility_manager, const PlaneSet* sets, int count)
    {
        auto vis = visibility_manager->data;

        vis->visible_object_count = 0;
        vis->visible_subitem_count = 0;
        if (!vis->objects_begin)
            return;

        const auto object_count = vis->objects_end - vis->objects_begin;
        for (int i = 0; i < object_count; ++i) {
            Object* obj = vis->objects_begin[i]->object;

            const auto hit = box_test_multiple(&obj->box, sets, count);
            obj->visible = (hit != BoxTestResult::Outside);
            vis->box_test_results[i] = hit;
            if (hit == BoxTestResult::Outside)
                continue;

            vis->visible_object_indices[vis->visible_object_count] = i;
            vis->visible_object_count++;

            for (SubItem* sub : std::span(obj->sub_items_begin, obj->sub_items_end)) {
                const auto hit = box_test_multiple(&sub->box, sets, count);
                vis->subitem_box_test_results[sub->id].box_test_result = hit;

                if (hit == BoxTestResult::Outside)
                    continue;

                vis->visible_subitem_ids[vis->visible_subitem_count] = sub->id;
                vis->visible_subitem_count++;
            }
        }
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

    // One cull for all screens together (multiview)
    void cull_all_screens(void* p)
    {
        auto* world = static_cast<CHH_World*>(p);
        if (auto cam = get_cull_camera(world); cam) {
            const auto& views = dx::multiview_targets;

            PlaneSet sets[std::size(dx::screen_targets)];
            for (size_t s = 0; s < views.size(); ++s)
                sets[s] = make_world_planes(cam, clip_matrix(views[s]));

            cull_union(world->visibility_manager, sets, static_cast<int>(views.size()));
        }
    }

}
