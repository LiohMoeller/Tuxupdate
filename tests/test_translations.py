from pathlib import Path
import re
import xml.etree.ElementTree as ET
import unittest


class TranslationCatalogTest(unittest.TestCase):
    def test_all_eight_catalogs_cover_the_application(self):
        root = Path(__file__).parents[1]
        qml = (root / "qml/Main.qml").read_text()
        backend = (root / "src/updatebackend.cpp").read_text()
        required = {("Main", text) for text in re.findall(r'\bqsTr\("([^"]+)"\)', qml)}
        required.update(re.findall(r'\bqsTranslate\("([^"]+)",\s*"([^"]+)"\)', qml))
        required.update(
            ("UpdateBackend", text) for text in re.findall(r'\btr\("([^"]+)"\)', backend)
        )

        found = set()
        for path in sorted((root / "translations").glob("tuxupdate_*.ts")):
            catalog = ET.parse(path).getroot()
            found.add(catalog.attrib["language"])
            messages = {}
            for context in catalog.findall("context"):
                for message in context.findall("message"):
                    source = message.findtext("source")
                    translation = message.find("translation")
                    self.assertIsNotNone(translation, f"{path.name}: {source}")
                    self.assertTrue(translation.text and translation.text.strip(),
                                    f"{path.name}: {source}")
                    self.assertIsNone(translation.get("type"), f"{path.name}: {source}")
                    self.assertCountEqual(re.findall(r"%[1-9]\d*|%n", source),
                                          re.findall(r"%[1-9]\d*|%n", translation.text),
                                          f"{path.name}: {source}")
                    messages[context.findtext("name"), source] = translation.text
            self.assertFalse(required - messages.keys(),
                             f"{path.name}: missing {sorted(required - messages.keys())}")
        self.assertEqual(found, {"de", "en", "fr", "it", "es", "nl", "pt_BR", "ja"})


if __name__ == "__main__":
    unittest.main()
