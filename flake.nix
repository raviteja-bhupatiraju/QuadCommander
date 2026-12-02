{
  description = "Quad Commander: a quad-pane file manager";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs = { self, nixpkgs }:
    let
      systems = [ "x86_64-linux" "aarch64-linux" ];
      forAll = f: nixpkgs.lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});
    in {
      packages = forAll (pkgs: rec {
        quadcommander = pkgs.callPackage ./nix/package.nix { };
        default = quadcommander;
      });
      apps = forAll (pkgs: rec {
        quadcommander = { type = "app"; program = "${self.packages.${pkgs.system}.quadcommander}/bin/quadcommander"; };
        default = quadcommander;
      });
      overlays.default = final: _prev: { quadcommander = final.callPackage ./nix/package.nix { }; };
    };
}
