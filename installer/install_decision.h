#ifndef PNE_INSTALL_DECISION_H
#define PNE_INSTALL_DECISION_H
/* Pure launch decision for the installer/menu app (host-tested
   in tests/test_menu_input.cpp; no PS4 ABI crosses here).
   The app is Deniz's configuration menu first: once this PKG's
   PRX was installed and registered, later launches must open
   the menu only and never overwrite the plugin on disk -- a
   newer PRX deployed by FTP would otherwise be silently
   downgraded to the PKG-bundled copy every time the menu is
   opened just to change a setting.
   - marker + PRX present + plugins.ini complete: menu only.
   - marker + PRX present, plugins.ini incomplete (entry or
     load-notification missing): repair plugins.ini only.
     Recopying the bundled PRX just to fix the ini would
     downgrade a newer deployed PRX for no reason.
   - anything else (no proof this exact bundled PRX was
     installed, or the installed copy went missing): install,
     then menu. */
typedef enum PneInstallDecision {
    PNE_INSTALL_THEN_MENU = 0,
    PNE_MENU_ONLY_ALREADY_INSTALLED = 1,
    PNE_CONFIGURE_ONLY = 2
} PneInstallDecision;

static inline PneInstallDecision pne_install_decision(
    int marker_matches_bundled_prx, int dest_prx_present,
    int loader_configured) {
    if (marker_matches_bundled_prx && dest_prx_present)
        return loader_configured
                   ? PNE_MENU_ONLY_ALREADY_INSTALLED
                   : PNE_CONFIGURE_ONLY;
    return PNE_INSTALL_THEN_MENU;
}
#endif
