#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numbers>
#include <optional>
#include <ranges>
#include <sstream>
#include <string>
#include <unordered_map>

#include <d3d9.h>

#include "RenderTarget.hpp"
#include "Util.hpp"

#include <vec2.hpp>
#include <vec3.hpp>
#include <vec4.hpp>

#define TOML_HEADER_ONLY 1
#include <toml.hpp>

#include <inicpp.h>

struct CameraConfig {
    glm::ivec4 extent;
    glm::ivec2 crop;
    double angle_adjustment;
    double bezel_x = 0.0;
    double bezel_y = 0.0;

    bool operator==(const CameraConfig& rhs) const
    {
        return extent == rhs.extent && crop == rhs.crop && angle_adjustment == rhs.angle_adjustment && bezel_x == rhs.bezel_x && bezel_y == rhs.bezel_y;
    }

    constexpr int& x() { return extent.x; }
    constexpr int& y() { return extent.y; }
    constexpr int& w() { return extent[2]; }
    constexpr int& h() { return extent[3]; }
    constexpr const int& x() const { return extent.x; }
    constexpr const int& y() const { return extent.y; }
    constexpr const int& w() const { return extent[2]; }
    constexpr const int& h() const { return extent[3]; }
};

struct ScreenSetup {
    double monitor_width;
    double eye_distance;
    double side_angle;

    bool operator==(const ScreenSetup& rhs) const = default;

    ScreenSetup clamped()
    {
        return ScreenSetup {
            .monitor_width = std::max(1.0, monitor_width),
            .eye_distance = std::max(1.0, eye_distance),
            .side_angle = std::clamp(side_angle, 0.0, 80.0),
        };
    }

    static ScreenSetup from_fov(double monitor_width, double aspect, double vertical_fov_rad)
    {
        const double half_w = std::tan(vertical_fov_rad / 2.0) * aspect;

        auto ret = ScreenSetup {
            .monitor_width = monitor_width,
            .eye_distance = monitor_width / (2.0 * half_w),
            .side_angle = 2.0 * std::atan(half_w) * 180.0 / std::numbers::pi,
        };

        return ret.clamped();
    }
};

struct Config {
    std::vector<std::optional<CameraConfig>> cameras;
    std::vector<std::reference_wrapper<std::optional<CameraConfig>>> valid_cameras;
    bool aa_center_screen_only = true;
    bool side_monitors_half_hz = false;
    std::optional<float> horizon_adjustment = std::nullopt;
    // Eye distance of the current car and camera. If unset, the one in screen_setup is used.
    std::optional<double> car_eye_distance = std::nullopt;
    bool multiview_rendering = true;
    ScreenSetup screen_setup;
    bool needs_legacy_conversion = false;

    void convert_from_legacy_fov(float vertical_fov_rad)
    {
        const auto& primary = *cameras[Primary];
        const double aspect = static_cast<double>(primary.w()) / static_cast<double>(primary.h());
        screen_setup = ScreenSetup::from_fov(screen_setup.monitor_width, aspect, vertical_fov_rad);
        needs_legacy_conversion = false;
    }

    Config& operator=(const Config& rhs)
    {
        cameras = rhs.cameras;
        valid_cameras = cameras | std::views::filter([](const auto& cam) { return cam.has_value(); }) | std::ranges::to<std::vector<std::reference_wrapper<std::optional<CameraConfig>>>>();
        std::sort(valid_cameras.begin(), valid_cameras.end(), [](auto& a, auto& b) { return a.get()->x() < b.get()->x(); });
        aa_center_screen_only = rhs.aa_center_screen_only;
        side_monitors_half_hz = rhs.side_monitors_half_hz;
        multiview_rendering = rhs.multiview_rendering;
        needs_legacy_conversion = rhs.needs_legacy_conversion;
        screen_setup = rhs.screen_setup;
        return *this;
    }

    bool operator==(const Config& rhs) const
    {
        return cameras == rhs.cameras
            && aa_center_screen_only == rhs.aa_center_screen_only
            && side_monitors_half_hz == rhs.side_monitors_half_hz
            && multiview_rendering == rhs.multiview_rendering
            && screen_setup == rhs.screen_setup;
    }

    bool write(const std::filesystem::path& path) const
    {
        std::ofstream f(path);
        if (!f.good()) {
            return false;
        }
        auto cams = toml::table { };
        for (const auto& [i, cam_opt] : enumerate(cameras)) {
            if (cam_opt.has_value()) {
                const auto cam = *cam_opt;
                const auto data = toml::table {
                    { "x", cam.extent[0] },
                    { "y", cam.extent[1] },
                    { "w", cam.extent[2] },
                    { "h", cam.extent[3] },
                    { "cropx", cam.crop.x },
                    { "cropy", cam.crop.y },
                    { "angle", cam.angle_adjustment },
                    { "bezel_x", cam.bezel_x },
                    { "bezel_y", cam.bezel_y },
                };
                if (i == Primary)
                    cams.insert_or_assign("center", data);
                if (i == Left)
                    cams.insert_or_assign("left", data);
                if (i == Right)
                    cams.insert_or_assign("right", data);
            }
        }
        toml::table out {
            { "anti_alias_center_screen_only", aa_center_screen_only },
            { "side_monitors_half_hz", side_monitors_half_hz },
            { "multiview_rendering", multiview_rendering },
            { "screen", cams },
            { "screen_setup", toml::table {
                                  { "monitor_width", screen_setup.monitor_width },
                                  { "eye_distance", screen_setup.eye_distance },
                                  { "side_angle", screen_setup.side_angle },
                              } },
        };

        f << out;
        f.close();
        return f.good();
    }

    static CameraConfig cameraconfig_from_toml(Config& cfg, const toml::table& tbl)
    {
        auto extent = glm::ivec4 {
            tbl["x"].value_or(0.0),
            tbl["y"].value_or(0.0),
            tbl["w"].value_or(0.0),
            tbl["h"].value_or(0.0),
        };

        auto crop = glm::ivec2 { tbl["cropx"].value_or(0), tbl["cropy"].value_or(0) };

        return CameraConfig {
            extent,
            crop,
            tbl["angle"].value_or(0.0),
            tbl["bezel_x"].value_or(0.0),
            tbl["bezel_y"].value_or(0.0),
        };
    }

    // A config with only the center screen, parsed like a config file so that the defaults come from one place
    static toml::table default_toml(glm::ivec4 extent)
    {
        return toml::table {
            { "screen", toml::table {
                            { "center", toml::table {
                                            { "x", extent[0] },
                                            { "y", extent[1] },
                                            { "w", extent[2] },
                                            { "h", extent[3] },
                                        } },
                        } },
            { "screen_setup", toml::table { } },
        };
    }

    static Config from_toml(const std::filesystem::path& path, glm::ivec4 defaultExtent)
    {
        toml::table parsed;
        auto cfg = Config { };

        const bool file_exists = std::filesystem::exists(path);
        if (!file_exists) {
            parsed = default_toml(defaultExtent);
        } else {
            try {
                parsed = toml::parse_file(path.c_str());
            } catch (const toml::parse_error& e) {
                MessageBoxA(nullptr, std::format("Failed to parse openRBRTriples.toml: {}. Please check the syntax.", e.what()).c_str(), "Parse error", MB_OK);
                parsed = default_toml(defaultExtent);
            }
        }

        if (parsed.size() == 0) {
            MessageBoxA(nullptr, "openRBRTriples.toml is empty, continuing with default config.", "Parse error", MB_OK);
            parsed = default_toml(defaultExtent);
        }

        auto cameras = parsed["screen"];
        if (cameras.is_table()) {
            cfg.cameras.resize(3);

            const auto center = cameras["center"];
            if (center) {
                cfg.cameras[Primary] = cameraconfig_from_toml(cfg, *center.as_table());
            } else {
                throw std::runtime_error("openRBRTriples.toml is invalid. No center screen defined.");
            }

            const auto left = cameras["left"];
            if (left) {
                const auto camera_cfg = cameraconfig_from_toml(cfg, *left.as_table());
                cfg.cameras[Left] = camera_cfg;
            } else {
                cfg.cameras[Left] = std::nullopt;
            }

            const auto right = cameras["right"];
            if (right) {
                const auto camera_cfg = cameraconfig_from_toml(cfg, *right.as_table());
                cfg.cameras[Right] = camera_cfg;
            } else {
                cfg.cameras[Right] = std::nullopt;
            }
        } else {
            throw std::runtime_error("Key 'screen' must be a table");
        }

        cfg.aa_center_screen_only = parsed["anti_alias_center_screen_only"].value_or(true);
        // side_monitors_half_hz_btb_only of older configs limited the setting to BTB stages, which are no longer supported
        cfg.side_monitors_half_hz = parsed["side_monitors_half_hz"].value_or(false) && !parsed["side_monitors_half_hz_btb_only"].value_or(false);
        cfg.multiview_rendering = parsed["multiview_rendering"].value_or(true);

        const auto screen_setup = parsed["screen_setup"];
        cfg.needs_legacy_conversion = !screen_setup.is_table();
        cfg.screen_setup = ScreenSetup {
            .monitor_width = screen_setup["monitor_width"].value_or(597.0),
            .eye_distance = screen_setup["eye_distance"].value_or(600.0),
            .side_angle = screen_setup["side_angle"].value_or(45.0),
        }
                               .clamped();

        if (cfg.cameras.empty()) {
            cfg.cameras.emplace_back(CameraConfig {
                defaultExtent,
                { 0, 0 },
                0 });
        }

        cfg.valid_cameras = cfg.cameras | std::views::filter([](const auto& cam) { return cam.has_value(); }) | std::ranges::to<std::vector<std::reference_wrapper<std::optional<CameraConfig>>>>();
        std::sort(cfg.valid_cameras.begin(), cfg.valid_cameras.end(), [](auto& a, auto& b) { return a.get()->x() < b.get()->x(); });

        if (!file_exists && !cfg.write(path)) {
            MessageBoxA(nullptr, "Could not write openRBRTriples.toml", "Error", MB_OK);
        }

        return cfg;
    }

    static Config from_path(const std::filesystem::path& path, glm::ivec4 defaultExtent)
    {
        return from_toml(path / "openRBRTriples.toml", defaultExtent);
    }

    static std::optional<std::string> to_string(const std::filesystem::path& p)
    {
        return p.generic_string();
    }

    static std::optional<std::filesystem::path> resolve_car_ini_path(uint32_t car_id)
    {
        auto cars_ini_path = "Cars\\cars.ini";
        if (!std::filesystem::exists(cars_ini_path)) {
            dbg("Could not resolve car ini path");
            return std::nullopt;
        }

        try {
            ini::IniFile cars_ini(cars_ini_path);
            auto car_key = std::format("Car0{}", car_id);
            return std::filesystem::path(cars_ini[car_key]["IniFile"].as<std::string>()
                | std::ranges::views::filter([](char c) { return c != '"'; })
                | std::ranges::to<std::string>());
        } catch (...) {
            dbg("Could not resolve car ini path");
            return std::nullopt;
        }
    }

    static std::optional<std::filesystem::path> resolve_personal_car_ini_path(uint32_t car_id)
    {
        auto ini_file_path = resolve_car_ini_path(car_id);
        if (!ini_file_path) {
            return std::nullopt;
        }

        auto personal_filename = ini_file_path.value().filename();
        personal_filename.replace_extension("");
        personal_filename += "_personal";
        personal_filename.replace_extension(".ini");
        ini_file_path.value().replace_filename(personal_filename);

        return ini_file_path;
    }

    static bool insert_or_update_horizon_adjustment(uint32_t car_id, uint32_t camera_id, double horizon_adjustment)
    {
        auto camera_name = camera_id_to_personal_ini_camera_name(camera_id);
        if (!camera_name) {
            return false;
        }

        auto ini_path = resolve_personal_car_ini_path(car_id).and_then(to_string);
        if (!ini_path) {
            return false;
        }

        try {
            ini::IniFile personal_ini(ini_path.value());
            personal_ini[camera_name.value()]["openRBRTriples_horizonAdjustment"] = horizon_adjustment;
            personal_ini.save(ini_path.value());
        } catch (...) {
            dbg("Updating horizon adjustment failed");
            return false;
        }

        return true;
    }

    static float load_horizon_adjustment(uint32_t car_id, uint32_t camera_id)
    {
        auto camera_name = camera_id_to_personal_ini_camera_name(camera_id);
        if (!camera_name) {
            return 0.0f;
        }

        auto ini_path = resolve_personal_car_ini_path(car_id).and_then(to_string);
        if (!ini_path) {
            return 0.0f;
        }

        try {
            ini::IniFile personal_ini(ini_path.value());
            return personal_ini[camera_name.value()]["openRBRTriples_horizonAdjustment"].as<float>();
        } catch (...) {
            return 0.0f;
        }
    }

    // Removes the saved value if eye_distance is not set
    static bool update_car_eye_distance(uint32_t car_id, uint32_t camera_id, std::optional<double> eye_distance)
    {
        auto camera_name = camera_id_to_personal_ini_camera_name(camera_id);
        if (!camera_name) {
            return false;
        }

        auto ini_path = resolve_personal_car_ini_path(car_id).and_then(to_string);
        if (!ini_path) {
            return false;
        }

        try {
            ini::IniFile personal_ini(ini_path.value());
            if (eye_distance) {
                personal_ini[camera_name.value()]["openRBRTriples_eyeDistance"] = *eye_distance;
            } else {
                const auto section = personal_ini.find(camera_name.value());
                if (section == personal_ini.end() || section->second.erase("openRBRTriples_eyeDistance") == 0) {
                    return true;
                }
            }
            personal_ini.save(ini_path.value());
        } catch (...) {
            dbg("Updating car eye distance failed");
            return false;
        }

        return true;
    }

    static std::optional<double> load_car_eye_distance(uint32_t car_id, uint32_t camera_id)
    {
        auto camera_name = camera_id_to_personal_ini_camera_name(camera_id);
        if (!camera_name) {
            return std::nullopt;
        }

        auto ini_path = resolve_personal_car_ini_path(car_id).and_then(to_string);
        if (!ini_path) {
            return std::nullopt;
        }

        try {
            ini::IniFile personal_ini(ini_path.value());
            const auto section = personal_ini.find(camera_name.value());
            if (section == personal_ini.end()) {
                return std::nullopt;
            }
            const auto field = section->second.find("openRBRTriples_eyeDistance");
            if (field == section->second.end()) {
                return std::nullopt;
            }
            return std::max(1.0, field->second.as<double>());
        } catch (...) {
            return std::nullopt;
        }
    }

    static constexpr std::optional<std::string> camera_id_to_personal_ini_camera_name(uint32_t camera_id)
    {
        switch (camera_id) {
            case 0x1: return "Cam_external";
            case 0x3: return "Cam_bonnet";
            case 0x4: return "Cam_bonnet2";
            case 0x5: return "Cam_internal";
            default: return std::nullopt;
        }
    }
};
