let
  nixpkgs = builtins.fetchTree (builtins.fromJSON (builtins.readFile ./nixpkgs.json));
  pkgs = import nixpkgs.outPath { system = "x86_64-linux"; };
  aampRevision = "c94d0ce6ac8c85dd9776e8e57cd4a97584187193";
  github = owner: repo: rev: builtins.fetchTree { type = "github"; inherit owner repo rev; };
  layer = github "rdkcentral" "meta-rdk-oss-reference" "813997db83dd3b95a0e1483d601c5c7aaebe3546";
  dashRecipe = "${layer}/recipes-multimedia/libdash/libdash";
  libdash = pkgs.stdenv.mkDerivation {
    pname = "libdash-rdk";
    version = "3.0";
    src = github "bitmovin" "libdash" "f5b5d991af5fe5f285e8040c997b755d3d456b0d";
    sourceRoot = "source/libdash";
    patches = map (name: "${dashRecipe}/${name}") (
      builtins.filter (pkgs.lib.hasSuffix ".patch") (builtins.attrNames (builtins.readDir dashRecipe))
    );
    nativeBuildInputs = with pkgs; [ cmake pkg-config ];
    buildInputs = with pkgs; [ curl libxml2 zlib ];
    cmakeFlags = [ "-DCMAKE_POLICY_VERSION_MINIMUM=3.5" ];
    postInstall = ''
      install -Dm644 ${dashRecipe}/libdash.pc "$out/lib/pkgconfig/libdash.pc"
      sed -i "s|^prefix=.*|prefix=$out|" "$out/lib/pkgconfig/libdash.pc"
      install -Dm644 ../libdash/include/*.h -t "$out/include/libdash"
      for dir in xml mpd helpers network portable metrics; do
        install -Dm644 ../libdash/source/"$dir"/*.h -t "$out/include/libdash/$dir"
      done
    '';
  };
  playerInterface = pkgs.stdenv.mkDerivation {
    pname = "middleware-player-interface";
    cmakeFlags = [ "-DCMAKE_POLICY_VERSION_MINIMUM=3.5" "-DCMAKE_PLATFORM_UBUNTU=ON" ];
    version = "0.1.0";
    src = github "rdkcentral" "middleware-player-interface" "41d831a08bfa302325b7c97d9d35d507ffa3cef0";
    nativeBuildInputs = with pkgs; [ cmake pkg-config ];
    buildInputs = with pkgs; [ gst_all_1.gstreamer gst_all_1.gst-plugins-base openssl curl cjson libuuid libGL glew freeglut ];
  };
in
pkgs.stdenv.mkDerivation {
  pname = "aamp";
  version = "3.9.1";
  src = github "rdkcentral" "aamp" aampRevision;
  patches = [ ./build-info.patch ./mediaprocessor-cstdint.patch ];
  nativeBuildInputs = with pkgs; [ cmake pkg-config patchelf ];
  buildInputs = with pkgs; [
    libdash playerInterface gst_all_1.gstreamer gst_all_1.gst-plugins-base
    curl libxml2 openssl cjson libuuid readline
  ];
  cmakeFlags = [ "-DCMAKE_POLICY_VERSION_MINIMUM=3.5" "-DAAMP_BUILD_REVISION=${aampRevision}" ];
  buildFlags = [ "aamp-cli" ];
  installPhase = ''
    runHook preInstall
    install -Dm755 aamp-cli "$out/bin/aamp-cli"
    install -Dm755 libaamp.so "$out/lib/libaamp.so"
    install -Dm755 support/aampmetrics/libmetrics.so "$out/lib/libmetrics.so"
    for elf in "$out/bin/aamp-cli" "$out/lib/libaamp.so" "$out/lib/libmetrics.so"; do
      oldRpath=$(patchelf --print-rpath "$elf")
      rpath="$out/lib"
      IFS=: read -ra entries <<< "$oldRpath"
      for entry in "''${entries[@]}"; do
        case "$entry" in
          /nix/store/*) rpath="$rpath:$entry" ;;
        esac
      done
      patchelf --set-rpath "$rpath" "$elf"
    done
    runHook postInstall
  '';
}
