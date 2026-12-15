from pathlib import Path
import unittest
class ReleaseNotesTest(unittest.TestCase):
    def test_release_notes_directory_exists(self):
        self.assertTrue((Path(__file__).parents[1] / "data" / "release-notes").is_dir())
if __name__ == "__main__":
    unittest.main()
