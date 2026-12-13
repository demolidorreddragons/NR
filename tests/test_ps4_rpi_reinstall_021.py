import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
SCRIPT = (ROOT / "tools/ps4-rpi-reinstall-021.ps1").read_text()
WORKFLOW = (ROOT / ".github/workflows/ps4-rpi-reinstall-021.yml").read_text()


class RpiReinstall021Contract(unittest.TestCase):
    def test_exact_package_and_title(self):
        self.assertIn('DLSZIKA-experimental-0.21.pkg', SCRIPT)
        self.assertIn('fb7f7dc7b27363f17f822b6d3987c7e12ba0a1cb70ead95d7a00d7f094893120', SCRIPT)
        self.assertIn('$TitleId = "PNEU00001"', SCRIPT)
        self.assertIn('$ExpectedBytes = 7077888', SCRIPT)

    def test_manual_only_and_confirmation(self):
        self.assertIn('workflow_dispatch:', WORKFLOW)
        self.assertNotIn('workflow_run:', WORKFLOW)
        self.assertNotIn('push:', WORKFLOW)
        self.assertIn("inputs.confirm == 'REINSTALL-0.21'", WORKFLOW)
        self.assertIn('[self-hosted, Windows, X64, ps4-lan]', WORKFLOW)

    def test_order_and_terminal_verification(self):
        staged = SCRIPT.index('Assert-Pkg $pkg "STAGED_PKG"')
        uninstall = SCRIPT.index('/api/uninstall_game')
        install = SCRIPT.index('/api/install"')
        installed = SCRIPT.index('Assert-Pkg $installedPkg "INSTALLED_PKG"')
        self.assertLess(staged, uninstall)
        self.assertLess(uninstall, install)
        self.assertLess(install, installed)
        self.assertIn('/api/get_task_progress', SCRIPT)
        self.assertIn('/user/app/$TitleId/app.pkg', SCRIPT)

    def test_no_binloader_or_broad_delete(self):
        self.assertNotIn('9090', SCRIPT)
        self.assertNotIn('Remove-Item -Recurse', SCRIPT)
        self.assertNotIn('uninstall_ac', SCRIPT)


if __name__ == '__main__':
    unittest.main()
