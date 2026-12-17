from pathlib import Path
import unittest

ROOT = Path(__file__).parents[1]

class UpdateAuthorizationTest(unittest.TestCase):
    def test_foreground_can_authenticate_without_relaxing_background(self):
        backend = (ROOT / "src/updatebackend.cpp").read_text()
        foreground, background = backend.split("int UpdateBackend::backgroundCheck()", 1)
        self.assertIn('method=="Acquire" || method=="Install"', foreground)
        self.assertIn("msg.setInteractiveAuthorizationAllowed(interactive)", foreground)
        self.assertNotIn("setInteractiveAuthorizationAllowed", background)
        self.assertIn('acquire.setArguments({QString(),QVariant::fromValue(quint64(0))})', background)
        self.assertIn('m_settings.setValue("downloadedVersion",acquiredVersion)', background)
        self.assertNotIn('m_settings.setValue("downloadedVersion",version)', background)
        self.assertIn('m_settings.setValue("lastAvailableVersion",m_availableVersion)', foreground)

    def test_update_actions_follow_check_version_install_order(self):
        qml = (ROOT / "qml/Main.qml").read_text()
        self.assertLess(qml.index('qsTr("Check for updates")'), qml.index('qsTr("Version %1 is available.")'))
        self.assertLess(qml.index('qsTr("Version %1 is available.")'), qml.index('qsTr("Download and install")'))

if __name__ == "__main__":
    unittest.main()
