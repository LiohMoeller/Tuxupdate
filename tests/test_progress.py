from pathlib import Path
import unittest

ROOT = Path(__file__).parents[1]

class ProgressTest(unittest.TestCase):
    def test_observe_background_and_terminal_jobs_without_activating_daemon(self):
        source = (ROOT / "src/updatebackend.cpp").read_text()
        self.assertIn("QDBusServiceWatcher::WatchForRegistration", source)
        self.assertIn('interface=="org.freedesktop.sysupdate1.Job"', source)
        observer = source.split("void UpdateBackend::observeJobs()", 1)[1].split("void UpdateBackend::syncBackgroundState()", 1)[0]
        self.assertIn("msg.setAutoStartService(false)", observer)
        self.assertIn('m_phase="external-"+type', observer)
        self.assertIn("m_progress=qBound(0,int(percent),100)", observer)
        self.assertNotIn("protect()", observer)
        self.assertIn("m_settings.sync()", source.split("void UpdateBackend::syncBackgroundState()", 1)[1])
    def test_progress_uses_actual_server_value_and_indeterminate_submission(self):
        qml = (ROOT / "qml/Main.qml").read_text()
        self.assertIn("indeterminate: updateBackend.busy && !updateBackend.progressKnown", qml)
        self.assertIn('qsTr("%1%").arg(updateBackend.progress)', qml)
        self.assertIn("updateBackend.busy ? updateBackend.status", qml)

if __name__ == "__main__":
    unittest.main()
