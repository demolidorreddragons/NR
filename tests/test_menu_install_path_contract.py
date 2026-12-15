#!/usr/bin/env python3
"""Menu install path qualification (host contract, no deploy).

PKG 024 claimed APP_VER 01.19 (docs/PKG_INSTALLER.md): the built menu PKG must be strictly newer, the menu
must log entered/config/save/exit, config save must keep a
backup and roll back on verify failure, and the installer
must record the menu exit code instead of hiding it behind OK.
"""
import pathlib, re
ROOT = pathlib.Path(__file__).resolve().parents[1]
build = (ROOT/"tools/build_pkg.sh").read_text()
m = re.search(r'APP_VERSION="\$\{APP_VERSION:-(\d+)\.(\d+)\}"', build)
assert m, "APP_VERSION default not found"
assert (int(m.group(1)), int(m.group(2))) == (1, 24), \
    "menu PKG must be exactly PKG 029 APP_VER 01.24"
assert "not newer than PKG 028 01.23" in build
assert int((ROOT/"PKG_BUILD_NUMBER").read_text()) == 29
menu = (ROOT/"installer/menu_app.cpp").read_text()
for token in ("ps4_neural_engine_menu.log", "menu entered",
              "menu config absent", "menu config %s entries=",
              "menu config saved entries=", ".pne-bak",
              "stage=verify_rolled_back",
              "stage=rename_rolled_back",
              "stage=backup_rename",
              "stage=existing_unreadable",
              "close blocked until a save lands",
              '"submit_flip_failed"',
              'menu_exit(19, "rasterize_failed")',
              "menu exit code=%d stage=%s",
              'menu_exit(0, "closed")',
              'menu_exit(18, "no_pad_timeout")',
              'menu_exit(11, "videoout_open")'):
    assert token in menu, token
installer = (ROOT/"installer/main.c").read_text()
assert "menu exit code=%d" in installer
assert "ps4_neural_engine_menu.log" in installer
# Menu-first: install once (marker), then menu only; install
# failure still opens the menu instead of returning before it.
for token in ("ps4_neural_engine_pkg_installed.txt",
              "PNE_MENU_ONLY_ALREADY_INSTALLED",
              "PNE_CONFIGURE_ONLY",
              "menu only; this PKG PRX was already installed",
              "configure only; plugins.ini repaired",
              "show_load_notification",
              "install marker could not be written",
              "menu aberto mesmo assim"):
    assert token in installer, token
assert installer.rindex("run_menu()") > installer.index("install_code = 2")
# Exact-fit files are not oversize: read_config and the
# marker reader peek one byte instead of trusting feof
# after a full-buffer fread (capacity-1 bytes exactly).
assert installer.count("fgetc(in) != EOF") >= 2
assert "Exact-fit is not oversize" in installer
# Exit crash (PKG 019, klog 49156006239): returning from
# main reaches musl _exit -> SIGSYS (signal 12). Every main
# return must go through exit_app -> LoadExec("exit"),
# resolved at runtime (no new direct eboot import).
for token in ("sceSystemServiceLoadExec", 'load_exec("exit", NULL)',
              "app exit code=%d via LoadExec exit",
              "libSceSystemService.sprx"):
    assert token in installer, token
main_body = installer[installer.index("int main(void)"):]
returns = re.findall(r"return ([^;]+);", main_body)
assert returns and all(r.startswith("exit_app(") for r in returns), returns
# Menu teardown: unregister VideoOut buffers before deleting
# the flip equeue; pad/direct-memory released on close.
assert "void teardown_menu(" in menu
assert menu.index("vo.unregister_buffers(res->handle, 0);") < menu.index("rt.delete_equeue(res->queue)")
for token in ("scePadClose", "sceKernelReleaseDirectMemory",
              "menu theme=%u"):
    assert token in menu, token

# Plugin +x repair (0.20 VOP_ACCESS/Loaded 0): chmod/fchmod
# must stay runtime-resolved, never direct eboot imports.
for token in ('resolve_libkernel_symbol("fchmod")',
              'resolve_libkernel_symbol("chmod")',
              'make_executable_fd(out)',
              'make_executable_path(DEST_PRX)'):
    assert token in installer, token
assert "(void)fchmod(" not in installer
assert "(void)chmod(" not in installer
print("menu install path contract PASS")

# One shared FNV-1a fingerprint: installer marker, menu save
# log and plugin config log must use the same header, and the
# truncated pre-018 offset must not survive in those paths.
for rel in ("installer/main.c", "installer/menu_app.cpp",
            "platform/ps4/goldhen/plugin/main.c"):
    text = (ROOT/rel).read_text()
    assert "fnv1a64.h" in text, rel
    assert "1469598103934665603" not in text, rel
assert "14695981039346656037" in (ROOT/"installer/fnv1a64.h").read_text()
