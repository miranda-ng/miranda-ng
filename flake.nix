# Development shell for the acceptance harness that gates changes to protocols/JabberG.
#
# The authoritative build of Miranda NG is MSBuild + MSVC, which does not exist on this host, so
# the harness in research/ drives a real MSVC-ABI toolchain (clang-cl + an `xwin splat` sysroot)
# and a MinGW-w64 cross compiler over the same translation units, and judges an edit by the error
# signatures it ADDS to a recorded baseline. Before this shell existed every run had to be
# preceded by a hand-typed `nix shell '<nixpkgs>#legacyPackages.x86_64-linux.llvmPackages_21....'`.
#
#   nix develop                    # MSVC gate + MinGW cross: functions gate / cross / undef
#   nix develop .#host             # native crypto checks: gcc + OpenSSL
#   nix develop .#testlab          # live server stand: Prosody + tcpdump
#   bash research/dev.sh           # same thing, works from anywhere in the tree
#
# research/ is gitignored, so the harness itself is not versioned here; this file is, because the
# gate identities it pins have to outlive any single working session.
{
  description = "Dev shell for the Miranda NG JabberG compile/link gate harness";

  # `flake:nixpkgs` is the very source tree <nixpkgs> resolves to (NIX_PATH carries
  # `nixpkgs=flake:nixpkgs`), so the shell pins the same package set the baselines were recorded
  # with -- verified: the MinGW wrapper in this shell is /nix/store/b4pdkn2fwl6q51s1vas7wnbgi0l4rbk8-
  # x86_64-w64-mingw32-gcc-wrapper-16.2.0, byte-for-byte the path recorded in
  # research/baseline-jabberg.txt, and clang-cl reports the 21.1.8 that research/baseline-msvc.txt
  # records. Both gate scripts compare their recorded TOOLCHAIN against the live one, so a second,
  # differently-hashed LLVM would have meant "baseline taken with another compiler".
  #
  # flake.lock pins that input, which is what keeps the gates reproducible. After the channel
  # moves, run `nix flake update` here and re-record the baselines (MODE=baseline) -- do not
  # update one without the other.
  inputs.nixpkgs.url = "flake:nixpkgs";

  outputs = { self, nixpkgs }:
    let
      system = "x86_64-linux";
      pkgs = import nixpkgs { inherit system; };

      # Absolute rather than `self`: `self.outPath` is a store copy of the tree, while the gates
      # must read the live working tree they are about to judge.
      repo = "/home/sss/git/miranda/miranda-ng";

      # Same default research/undef-audit.sh already assumes. research/build-msvc.sh defaults to
      # $TMPDIR instead, and $TMPDIR is per-invocation here: every gate run would rebuild every
      # object and MODE=linkonly would find nothing to link.
      objdir = "${repo}/research/msvc/out";

      # Baked as derivation attributes, not `export` in shellHook: only then do they survive into
      # `nix develop -c <cmd>`, which is how the gates get driven non-interactively.
      #
      # LOGDIR matters for the MinGW gate only: research/check-build.sh keeps its per-TU logs
      # there, and under `nix develop` $TMPDIR is a fresh /tmp/nix-shell.XXXX per invocation, so
      # the log an edit just produced would be gone before it could be read. research/build-msvc.sh
      # assigns its own LOGDIR from OBJDIR unconditionally, so this cannot collide with it.
      gateEnv = {
        MIRANDA_REPO = repo;
        MSVC_SYSROOT = "${repo}/research/msvc/splat";
        OBJDIR = objdir;
        LINK_LOG = "${objdir}/link-audit.log";
        LOGDIR = "${objdir}/cross-logs";
      };

      gateHook = ''
        mkdir -p "$OBJDIR"
        if [ -d "$MSVC_SYSROOT/crt/include" ]; then sroot="ok"; else
          sroot="MISSING -- rebuild with the 'sysroot' function"; fi
        printf 'repo     %s\nsysroot  %s  (%s)\nobjdir   %s\nclang-cl %s\nlld-link %s\n' \
          "$MIRANDA_REPO" "$MSVC_SYSROOT" "$sroot" "$OBJDIR" \
          "$(command -v clang-cl || echo MISSING)" "$(command -v lld-link || echo MISSING)"

        # Thin wrappers over the harness; the modes stay as they are, so
        #   MODE=check gate protocols/JabberG/src/jabber_mam.cpp
        # behaves exactly like the documented command line.
        gate()  { bash "$MIRANDA_REPO/research/build-msvc.sh" "$@"; }
        cross() { bash "$MIRANDA_REPO/research/check-build.sh" "$@"; }
        undef() { bash "$MIRANDA_REPO/research/undef-audit.sh" "$@"; }
        # Rebuilds the sysroot: ~1-2 GB from Microsoft's servers, overwrites research/msvc/splat.
        sysroot() { ( cd "$MIRANDA_REPO/research/msvc" && XWIN_ACCEPT_LICENSE=true xwin splat --output ./splat ); }
      '';
    in
    {
      devShells.${system} = {
        # The gate shell. Deliberately free of anything that installs headers into the include
        # search path (OpenSSL's dev output and the like): the tree vendors its own
        # include/openssl, and a CPATH entry would let the system copy answer `<openssl/*.h>`
        # first -- the gate would then silently stop testing the headers that actually ship.
        default = pkgs.mkShell {
          name = "miranda-gates";
          packages = with pkgs; [
            # clang-unwrapped, not clang: the nixpkgs clang wrapper installs no clang-cl symlink.
            llvmPackages_21.clang-unwrapped
            llvmPackages_21.lld                          # lld-link is the only linker that can produce Jabber.dll
            llvmPackages_21.llvm                         # llvm-nm/-objdump/-readobj/-strings read the COFF in libs/win64
            pkgsCross.mingw-ucrt-x86_64.stdenv.cc        # research/check-build.sh: another compiler, same signature diff
            xwin                                         # rebuilds the sysroot
            p7zip bc                                     # absent from the base system
          ];
          inherit (gateEnv) MIRANDA_REPO MSVC_SYSROOT OBJDIR LINK_LOG LOGDIR;
          shellHook = gateHook;
        };

        # Native checks of the crypto layer (OMEMO v2 primitives, kept out of the plugin build).
        # Separate because OpenSSL's dev output lands in CPATH, where the MSVC gate must not see it.
        host = pkgs.mkShell {
          name = "miranda-host-crypto";
          packages = with pkgs; [ gcc openssl ];
          nativeBuildInputs = [ pkgs.openssl ];          # dev output -> CPATH/LIBRARY_PATH for native builds
          MIRANDA_REPO = repo;
          shellHook = ''
            printf 'native cc %s\nopenssl   %s\n' "$(command -v gcc)" "$(openssl version)"
          '';
        };

        # Live-server stand. Prosody is the reference for the encrypted-message push-notification
        # regression; ejabberd is left out on purpose -- it drags in all of Erlang/OTP.
        testlab = pkgs.mkShell {
          name = "miranda-testlab";
          packages = with pkgs; [ prosody tcpdump openssl ];
          MIRANDA_REPO = repo;
          TESTLAB = "${repo}/research/testlab";
          shellHook = ''
            mkdir -p "$TESTLAB/logs"
            printf 'prosody %s\ntestlab %s\n' "$(prosody --version)" "$TESTLAB"
          '';
        };
      };
    };
}
