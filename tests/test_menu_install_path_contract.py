#!/usr/bin/env python3
"""Menu install path qualification (host contract, no deploy).

Installed PNEU00001 is APP_VER 01.10 (docs/PKG_INSTALLER.md
audit): the built menu PKG must be strictly newer, the menu
must log entered/config/save/exit, config save must keep a
backup and roll back on verify failure, and the installer
must record the menu exit code instead of hiding it behind OK.
"""
import pathlib, re
ROOT = pathlib.Path(__file__).resolve().parents[1]
build = (ROOT/"tools/build_pkg.sh").read_text()
m = re.search(r'APP_VERSION="\$\{APP_VERSION:-(\d+)\.(\d+)\}"', build)
assert m, "APP_VERSION default not found"
assert (int(m.group(1)), int(m.group(2))) > (1, 11), \
    "menu PKG must be newer than installed 01.10 and PKG 016 01.11"
assert "not newer than installed 01.10" in build
assert int((ROOT/"PKG_BUILD_NUMBER").read_text()) > 16
menu = (ROOT/"installer/menu_app.cpp").read_text()
for token in ("ps4_neural_engine_menu.log", "menu entered",
              "menu config absent", "menu config %s entries=",
              "menu config saved entries=", ".pne-bak",
              "stage=verify_rolled_back",
              "stage=rename_rolled_back",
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
              "menu only; this PKG PRX was already installed",
              "menu aberto mesmo assim"):
    assert token in installer, token
assert installer.rindex("run_menu()") > installer.index("install_code = 2")
print("menu install path contract PASS")
