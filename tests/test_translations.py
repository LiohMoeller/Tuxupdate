from pathlib import Path
import xml.etree.ElementTree as ET
import unittest
class TranslationCatalogTest(unittest.TestCase):
    def test_all_eight_catalogs_exist_and_are_complete(self):
        root = Path(__file__).parents[1] / "translations"
        expected = {"de", "en", "fr", "it", "es", "nl", "pt_BR", "ja"}
        found = set()
        for path in root.glob("tuxphone-update_*.ts"):
            tree = ET.parse(path)
            language = tree.getroot().attrib["language"]
            found.add(language)
            for message in tree.findall(".//message"):
                self.assertTrue(message.findtext("translation"), f"{path}: {message.findtext('source')}")
        self.assertEqual(found, expected)
if __name__ == "__main__":
    unittest.main()
