#!/usr/bin/env python3
"""Exercise catalogue validation, device coverage, and shipped font coverage."""
import json
from pathlib import Path
import re
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from asset_generation.translations import OFFLINE_ADMIN_PREFIX, load_catalogues, load_strings


class TranslationCatalogueTests(unittest.TestCase):
    def catalogues(self, english, german):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        path = Path(directory.name)
        (path / "strings.en.txt").write_text(english)
        (path / "strings.de.txt").write_text(german)
        return load_catalogues(path)

    def test_unicode_escapes_and_equals(self):
        catalogues = self.catalogues("text=Line\\npath\\\\file\\=value=tail\n", "text=März\\nPfad\\\\Datei\\=Wert=Ende\n")
        self.assertEqual(catalogues["de"]["text"], "März\nPfad\\Datei=Wert=Ende")

    def test_empty_translation_falls_back(self):
        self.assertEqual(self.catalogues("text=English\n", "text=\n")["de"]["text"], "English")

    def test_duplicate_and_invalid_keys(self):
        for source in ("text=One\ntext=Two\n", "Bad key=One\n", "missing separator\n", "text=bad\\q\n"):
            with self.subTest(source=source), self.assertRaises(ValueError):
                self.catalogues(source, "text=Deutsch\n")

    def test_keys_must_match(self):
        for german in ("", "extra=Deutsch\n", "text=Deutsch\nextra=Extra\n"):
            with self.subTest(german=german), self.assertRaises(ValueError):
                self.catalogues("text=English\n", german)

    def test_placeholders_may_move_but_must_match(self):
        self.catalogues("text={count} years ago\n", "text=vor {count} Jahren\n")
        for german in ("text=vor Jahren\n", "text=vor {number} Jahren\n", "text={count} {count}\n"):
            with self.subTest(german=german), self.assertRaises(ValueError):
                self.catalogues("text={count} years ago\n", german)

    def test_ambiguous_refresh_text_is_rejected(self):
        with self.assertRaisesRegex(ValueError, "Ambiguous"):
            self.catalogues("one=One\ntwo=Two\n", "one=Gleich\ntwo=Gleich\n")
        # Shared full/short month names are fine if every translation agrees.
        self.catalogues("one=May\ntwo=May\n", "one=Mai\ntwo=Mai\n")
        # Web controls use keys and do not participate in display text lookup.
        self.catalogues("one=One\noffline_admin_two=Two\n", "one=Gleich\noffline_admin_two=Gleich\n")

    def test_every_firmware_key_is_in_catalogue(self):
        english = load_catalogues()["en"]
        paths = list((ROOT / "common").rglob("*.yaml")) + list((ROOT / "devices").rglob("*.yaml"))
        paths += [p for p in (ROOT / "components/espframe").glob("*.h") if p.name != "i18n_generated.h"]
        for path in paths:
            for key in re.findall(r'espframe_i18n_key\("([^"]+)"\)', path.read_text()):
                self.assertIn(key, english, str(path))

    def test_every_catalogue_is_declared_as_a_generated_source(self):
        project = json.loads((ROOT / "product/contract/project.json").read_text())
        for path in (ROOT / "product/translations").glob("strings.*.txt"):
            self.assertIn(path.relative_to(ROOT).as_posix(), project["generated_asset_sources"])

    def test_shipped_strings_fit_existing_ui_fonts(self):
        fonts = (ROOT / "devices/guition-esp32-p4-jc8012p4a1/assets/fonts.yaml").read_text()
        latin = re.search(r'  latin_extended_glyphs: >-\n((?:    .*\n)+)', fonts)[1]
        additional = re.search(r'  greek_cyrillic_vietnamese_glyphs: >-\n((?:    .*\n)+)', fonts)[1]
        cyrillic = re.search(r'  cyrillic_translation_glyphs: >-\n((?:    .*\n)+)', fonts)[1]
        hebrew_ui = re.search(r'  hebrew_ui_glyphs: "([^"]+)"', fonts)[1]
        hebrew = json.loads(re.search(r'  hebrew_location_glyphs: (".*")', fonts)[1])
        glyphs = set(latin + additional + cyrillic + hebrew_ui + hebrew) | {"\n"}
        for font_id in ("noto_400_46_font", "noto_400_30_font", "noto_400_28_font", "noto_400_32_font"):
            block = re.search(rf'    id: {font_id}\n(.*?)(?=\n  - file:|\Z)', fonts, re.S)[0]
            self.assertIn("${cyrillic_translation_glyphs}", block, font_id)
            self.assertIn("Noto Sans Hebrew@400", block, font_id)
            self.assertIn("${hebrew_ui_glyphs}", block, font_id)
        for code, strings in load_catalogues().items():
            for key, value in strings.items():
                if not key.startswith(OFFLINE_ADMIN_PREFIX):
                    self.assertFalse(set(value) - glyphs, f"{code}:{key} missing font glyphs")

    def test_month_names_start_with_capitals(self):
        for code, strings in load_catalogues().items():
            for key, value in strings.items():
                if re.fullmatch(r"month(?:_short)?_\d{2}", key):
                    first = value[0]
                    self.assertTrue(first.isupper() or first.lower() == first.upper(),
                                    f"{code}:{key} must start with a capital or uncased letter")

    def test_english_connection_messages_preserve_contract(self):
        english = load_catalogues()["en"]
        project = json.loads((ROOT / "product/contract/project.json").read_text())
        self.assertEqual(english["invalid_api_key"], project["connection_invalid_api_key_title"])
        self.assertEqual(english["connection_failed"], project["connection_unavailable_title"])


if __name__ == "__main__":
    unittest.main()
