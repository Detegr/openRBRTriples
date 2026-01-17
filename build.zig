const std = @import("std");
const version = @import("build.zig.zon").version;
const zcc = @import("compile_commands");

const OPENRBRTriples_VERSION = .{
    .openRBRTriples_Major = "0",
    .openRBRTriples_Minor = "4",
    .openRBRTriples_Patch = "0",
    .openRBRTriples_Tweak = "0",
    .openRBRTriples_TweakStr = "-dev",
};

pub fn build(b: *std.Build) void {
    const supported_targets = &.{
        std.Target.Query{ .cpu_arch = .x86, .os_tag = .windows, .abi = .gnu },
    };
    const target = b.standardTargetOptions(.{
        .default_target = supported_targets[0],
        .whitelist = supported_targets,
    });
    const optimize = b.standardOptimizeOption(.{});

    const minhook = b.dependency("minhook", .{
        .target = target,
        .optimize = optimize,
    }).module("minhook");

    const dxvk = b.dependency("dxvk", .{
        .target = target,
        .optimize = optimize,
    });

    const dll = b.addLibrary(.{
        .name = "openRBRTriples",
        .linkage = .dynamic,
        .root_module = b.createModule(.{
            .target = target,
            .optimize = optimize,
        }),
    });

    dll.root_module.addImport("minhook", minhook);
    for (minhook.include_dirs.items) |dir| {
        dll.addIncludePath(dir.path);
    }

    dll.linkLibC();
    dll.linkLibCpp();
    dll.addCSourceFiles(.{ .files = &.{
        "src/API.cpp",
        "src/Dx.cpp",
        "src/Globals.cpp",
        "src/Menu.cpp",
        "src/RBR.cpp",
        "src/RenderTarget.cpp",
        "src/UI.cpp",
        "src/openRBRTriples.cpp",

        "thirdparty/imgui-1.91.5/imgui.cpp",
        "thirdparty/imgui-1.91.5/imgui_draw.cpp",
        "thirdparty/imgui-1.91.5/imgui_tables.cpp",
        "thirdparty/imgui-1.91.5/imgui_widgets.cpp",
        "thirdparty/imgui-1.91.5/backends/imgui_impl_dx9.cpp",
        "thirdparty/imgui-1.91.5/backends/imgui_impl_win32.cpp",
    }, .flags = &.{
        "-Wno-ignored-attributes",
        "--std=c++23",
    } });

    dll.addIncludePath(.{ .cwd_relative = "thirdparty" });
    dll.addIncludePath(.{ .cwd_relative = "thirdparty/glm" });
    dll.addIncludePath(.{ .cwd_relative = "thirdparty/imgui-1.91.5" });

    const versionHeader = b.addConfigHeader(
        .{
            .style = .{ .cmake = b.path("src/Version.hpp.in") },
            .include_path = "Version.hpp",
        },
        OPENRBRTriples_VERSION,
    );

    const resourceFile = b.addConfigHeader(
        .{
            .style = .{ .cmake = b.path("src/Version.rc.in") },
            .include_path = "Version.rc",
        },
        OPENRBRTriples_VERSION,
    );

    dll.addConfigHeader(versionHeader);
    dll.addWin32ResourceFile(.{ .file = resourceFile.getOutput() });
    dll.linkLibrary(dxvk.artifact("d3d9"));

    dll.linkSystemLibrary("d3d9");
    dll.linkSystemLibrary("dwmapi");
    dll.linkSystemLibrary("gdi32");

    b.installArtifact(dll);

    // For compile_commands.json
    var targets: std.ArrayListUnmanaged(*std.Build.Step.Compile) = .empty;
    targets.append(b.allocator, dll) catch @panic("OOM");
    _ = zcc.createStep(b, "cdb", targets.toOwnedSlice(b.allocator) catch @panic("OOM"));
}
