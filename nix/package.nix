{ lib, stdenv, cmake, ninja, pkg-config, wrapGAppsHook3, wxGTK32, gtk3, librsvg }:

stdenv.mkDerivation {
  pname = "quadcommander";
  version = "0.1.0";

  # Only the sources: build trees, packages and VCS data stay out of the store path.
  src = lib.cleanSourceWith {
    src = ../.;
    filter = path: type:
      let name = baseNameOf path; in
      !(builtins.elem name [ "build" "dist" ".git" ".cache" "graphify-out" "result" ])
      && !(lib.hasPrefix "build-" name);
  };

  nativeBuildInputs = [ cmake ninja pkg-config wrapGAppsHook3 ];
  buildInputs = [ wxGTK32 gtk3 librsvg ];

  # The tests fetch doctest at configure time, which the sandbox forbids.
  cmakeFlags = [
    "-DQC_BUILD_TESTS=OFF"
    "-DQC_BUILD_TOOLS=OFF"
    "-DQC_WARNINGS_AS_ERRORS=OFF"
  ];

  meta = {
    description = "Quad-pane file manager with tabs, workspaces and an integrated terminal";
    homepage = "https://github.com/raviteja-bhupatiraju/QuadCommander";
    license = lib.licenses.mit;
    platforms = lib.platforms.linux;
    mainProgram = "quadcommander";
  };
}
