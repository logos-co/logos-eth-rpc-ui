{
  description = "Logos eth_rpc_ui — device-wide JSON-RPC endpoints and verified routing for every Logos wallet on this device.";

  inputs = {
    logos-module-builder.url = "github:logos-co/logos-module-builder";
    # The dependency must build against THIS module-builder. Without the follows it drags
    # its own, and a skewed generated ABI segfaults the module inside provider init.
    eth_rpc_module = {
      url = "github:logos-co/logos-evm-eth-rpc-module";
      inputs.logos-module-builder.follows = "logos-module-builder";
    };
    # The consensus-layer providers the verified proxy reads, edited per chain here.
    beacon_api_module = {
      url = "github:logos-co/logos-evm-beacon-api-module";
      inputs.logos-module-builder.follows = "logos-module-builder";
    };
    # contracts/intents.lidl, for the backend's modules().bind_intents(): the
    # file only, so nothing of intents_module is built or bundled.
    logos-intents-module = {
      url = "github:logos-co/logos-intents-module";
      inputs.logos-module-builder.follows = "logos-module-builder";
    };
  };

  # mkLogosQmlModule, NOT mkLogosModule: the generic builder compiles the plugin but never
  # assembles the QML, so the .lgx step then fails with "view file not found in staged payload".
  outputs = inputs@{ logos-module-builder, logos-intents-module, ... }:
    let
      module = logos-module-builder.lib.mkLogosQmlModule {
        src = ./.;
        configFile = ./metadata.json;
        flakeInputs = inputs;
      };

      # An app whose backend asks for evm.rpc.configure through intents_module, and
      # provides evm.verified_routing.operate, for tests/intents.mjs. Not shipped.
      requester = logos-module-builder.lib.mkLogosQmlModule {
        src = ./tests/fixtures/rpc_configure_requester;
        configFile = ./tests/fixtures/rpc_configure_requester/metadata.json;
        flakeInputs = { inherit logos-module-builder logos-intents-module; };
      };

      # `nix run .#ui-tests` with the requester installed beside the app. Requests open as they
      # would for an app a person installed: only soon after a click in the asking app's
      # screen (Basecamp's `dev` counts these as bundled, which open at once).
      withRequester = system: apps:
        let pkgs = logos-module-builder.inputs.nixpkgs.legacyPackages.${system};
        in apps // {
          ui-tests = {
            type = "app";
            program = "${pkgs.writeShellScript "eth-rpc-ui-tests" ''
              exec ${apps.ui-tests.program} --module ${requester.packages.${system}.install} \
                --intents-attention interactive "$@"
            ''}";
          };
        };

      # evm.rpc.configure through intents_module: the backend module takes
      # deliveries (the glue refuses them all when EthRpcUiBackend has no
      # deliver()), and its own metadata.json, which intents_module reads,
      # provides the intent as a hand-off.
      intentProvider = system:
        let
          pkgs = logos-module-builder.inputs.nixpkgs.legacyPackages.${system};
          lm = logos-module-builder.inputs.logos-module.packages.${system}.default;
          app = module.packages.${system}.default;
          ext = if pkgs.stdenv.hostPlatform.isDarwin then "dylib" else "so";
        in pkgs.runCommand "eth-rpc-ui-intent-provider" { nativeBuildInputs = [ pkgs.jq lm ]; } ''
          set -euo pipefail
          plugin=${app}/lib/eth_rpc_ui_backend_plugin.${ext}
          methods=$(lm methods "$plugin" --json | jq -c '[.[].name]')
          test "$methods" = '["view_endpoint","deliver"]' \
            || { echo "FAIL: the backend module's methods are $methods"; exit 1; }
          rc=0
          grep -aq "has no QString deliver" "$plugin" || rc=$?
          case $rc in
            0) echo "FAIL: EthRpcUiBackend has no deliver(), so every delivery is refused"; exit 1 ;;
            1) ;;
            *) echo "FAIL: grep failed ($rc)"; exit 1 ;;
          esac
          echo "PASS: the backend module hands deliveries to EthRpcUiBackend::deliver()"
          jq -e '.provides | any(.intent == "evm.rpc.configure" and .handoff == true)' \
            ${app}/lib/eth_rpc_ui_backend/metadata.json > /dev/null \
            || { echo "FAIL: the backend's metadata.json does not provide the hand-off"; exit 1; }
          echo "PASS: the backend's metadata.json provides evm.rpc.configure"
          touch $out
        '';

      # tests/backend: EthRpcUiBackend itself against fakes of the SDK the builder generates:
      # deliver() answering, the unload waiting for the answers and the routing ask, the routing
      # ask read again on every arm, and nothing calling a module once the app is closing.
      backendTests = system:
        let pkgs = logos-module-builder.inputs.nixpkgs.legacyPackages.${system};
        in pkgs.stdenv.mkDerivation {
          name = "eth-rpc-ui-backend-tests";
          src = ./.;
          nativeBuildInputs = [ pkgs.cmake pkgs.ninja ];
          buildInputs = [ pkgs.qt6.qtbase pkgs.qt6.qtremoteobjects ];
          dontWrapQtApps = true;
          cmakeDir = "../tests/backend";
          doCheck = true;
          checkPhase = "./deliver_test && ./unload_test && ./routing_test";
          installPhase = "touch $out";
        };
    in
    module // {
      apps = builtins.mapAttrs (system: apps:
        if system == "x86_64-windows" || !(apps ? ui-tests) then apps else withRequester system apps)
        module.apps;
      checks = builtins.mapAttrs
        (system: checks: if system == "x86_64-windows" then checks
                         else checks // { intent-provider = intentProvider system;
                                          backend-tests = backendTests system; })
        module.checks;
    };
}
