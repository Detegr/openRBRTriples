const std = @import("std");
const version = @import("build.zig.zon").version;
const zcc = @import("compile_commands");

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
        .optimize = .ReleaseFast,
    }).module("minhook");

    const dxvk = b.dependency("dxvk", .{
        .target = target,
        .optimize = optimize,
    });
    const d3d9 = dxvk.artifact("d3d9");

    const dxvk_241 = b.dependency("dxvk_241", .{
        .target = target,
        .optimize = optimize,
    });

    var mod =  b.createModule(.{
        .target = target,
        .optimize = optimize,
        .link_libc = true,
        .link_libcpp = true,
        .sanitize_c = .off,
    });

    mod.addImport("minhook", minhook);
    for (minhook.include_dirs.items) |dir| {
        mod.addIncludePath(dir.path);
    }

    mod.addCSourceFiles(.{ .files = &.{
        "src/API.cpp",
        "src/Dx.cpp",
        "src/Globals.cpp",
        "src/HedgeHog.cpp",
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

    mod.addIncludePath(.{ .cwd_relative = "thirdparty" });
    mod.addIncludePath(.{ .cwd_relative = "thirdparty/glm" });
    mod.addIncludePath(.{ .cwd_relative = "thirdparty/imgui-1.91.5" });
    mod.addIncludePath(.{ .dependency = .{ .dependency = dxvk, .sub_path = "include" }});

    const dll = b.addLibrary(.{
        .name = "openRBRTriples",
        .linkage = .dynamic,
        .root_module = mod,
    });

    const semver = comptime std.SemanticVersion.parse(version) catch @compileError("build.zig.zon must specify a semantic version");
    const versionHeader = b.addConfigHeader(
        .{
            .style = .{ .cmake = b.path("src/Version.hpp.in") },
            .include_path = "Version.hpp",
        },
        .{ .openRBRTriples_Version = version },
    );

    const resourceFile = b.addConfigHeader(
        .{
            .style = .{ .cmake = b.path("src/Version.rc.in") },
            .include_path = "Version.rc",
        },
        .{
            .openRBRTriples_Version = version,
            .openRBRTriples_WindowsVersion = b.fmt("{d},{d},{d},0", .{ semver.major, semver.minor, semver.patch }),
        },
    );

    mod.addConfigHeader(versionHeader);
    mod.addWin32ResourceFile(.{ .file = resourceFile.getOutputFile() });
    mod.linkLibrary(d3d9);

    //mod.linkSystemLibrary("d3d9", .{});
    mod.linkSystemLibrary("dwmapi", .{});
    mod.linkSystemLibrary("gdi32", .{});

    b.getInstallStep().dependOn(&b.addInstallArtifact(dll, .{
        .dest_dir = .{ .override = .{ .custom = "Plugins" } },
        .implib_dir = .disabled,
        .pdb_dir = .{ .override = .{ .custom = "Plugins" } },
    }).step);

    b.getInstallStep().dependOn(&b.addInstallArtifact(d3d9, .{
        .dest_dir = .{ .override = .{ .custom = "." } },
        .h_dir = .disabled,
        .implib_dir = .disabled,
    }).step);

    b.getInstallStep().dependOn(&b.addInstallArtifact(dxvk_241.artifact("d3d9"), .{
        .dest_dir = .{ .override = .{ .custom = "." } },
        .h_dir = .disabled,
        .implib_dir = .disabled,
        .pdb_dir = .disabled,
        .dest_sub_path="d3d9.dll.2.4.1",
    }).step);

    // For compile_commands.json
    var targets: std.ArrayListUnmanaged(*std.Build.Step.Compile) = .empty;
    targets.append(b.allocator, dll) catch @panic("OOM");
    var cdb_step = zcc.createStep(b, "cdb", targets.toOwnedSlice(b.allocator) catch @panic("OOM"));
    cdb_step.dependOn(&d3d9.step);
}
