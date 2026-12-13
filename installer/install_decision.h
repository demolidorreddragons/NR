#ifndef PNE_INSTALL_DECISION_H
#define PNE_INSTALL_DECISION_H
/* Pure launch decision for the installer/menu app (host-tested
   in tests/test_menu_input.cpp; no PS4 ABI crosses here).
   The app is Deniz's configuration menu first: once this PKG's
   PRX was installed and registered, later launches must open
   the menu only and never overwrite the plugin on disk -- a
   newer PRX deployed by FTP would otherwise be silently
   downgraded to the PKG-bundled copy every time the menu is
   opened just to change a setting. Install runs only when
   there is no proof this exact bundled PRX was installed, or
   the installed copy / loader registration went missing. */
typedef enum PneInstallDecision {
    PNE_INSTALL_THEN_MENU = 0,
    PNE_MENU_ONLY_ALREADY_INSTALLED = 1
} PneInstallDecision;

static inline PneInstallDecision pne_install_decision(
    int marker_matches_bundled_prx, int dest_prx_present,
    int loader_registered) {
    if (marker_matches_bundled_prx && dest_prx_present &&
        loader_registered)
        return PNE_MENU_ONLY_ALREADY_INSTALLED;
    return PNE_INSTALL_THEN_MENU;
}
#endif
