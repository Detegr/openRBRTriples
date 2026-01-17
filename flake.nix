{
  description = "openRBRTriples";

  inputs = {
    nixpkgs.url = "github:nixos/nixpkgs?ref=nixos-unstable";
  };

  outputs = { self, nixpkgs }: {
    devShell.x86_64-linux = let
      pkgs = nixpkgs.legacyPackages.x86_64-linux;
    in pkgs.mkShell {
      buildInputs = [
        pkgs.clang-tools
        pkgs.glslang.bin
        pkgs.python3
        pkgs.zig
        pkgs.zls
      ];

      shellHook = ''
        export ZIG_GLOBAL_CACHE_DIR="$(pwd)/.zig-cache"
      '';
    };
  };
}
