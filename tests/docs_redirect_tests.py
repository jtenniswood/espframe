#!/usr/bin/env python3
"""Check the firmware Pages artifact without building the VitePress site."""

import runpy
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from xml.etree import ElementTree


ROOT = Path(__file__).resolve().parents[1]
stage_pages = runpy.run_path(str(ROOT / "docs/.vitepress/legacy-redirects.py"))["stage_pages"]


class LegacyPagesTests(unittest.TestCase):
    def test_stages_redirects_and_copies_public_assets(self):
        with TemporaryDirectory() as temp:
            root = Path(temp)
            public, output = root / "public", root / "output"
            routes = {
                "index": "",
                "install": "install",
                "translations": "translations",
                "screens/jc8012p4a1-v2": "screens/jc8012p4a1-v2",
                "immich-photo-frame": "",
                "c6-recovery": "firmware-update",
            }
            assets = {
                "ai.txt": b"discovery data",
                "public-page.html": b"public HTML",
                "firmware/beta/manifest.json": b'{"version":"beta"}',
                "webserver/app.js": b"device JavaScript",
                "webserver/style.css": b"device stylesheet",
            }
            for name, original in assets.items():
                path = public / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(original)

            stage_pages(public, output)

            for route, target in routes.items():
                with self.subTest(route=route):
                    html = (output / f"{route}.html").read_text(encoding="utf-8")
                    self.assertIn(f'rel="canonical" href="https://espframe.com/{target}"', html)
                    self.assertIn("window.location.replace(target.href)", html)
                    self.assertIn("target.search = window.location.search", html)
                    self.assertIn('<noscript><meta http-equiv="refresh"', html)
            overview = (output / "immich-photo-frame.html").read_text(encoding="utf-8")
            self.assertIn('"#privacy-model": "#privacy"', overview)
            for name, original in assets.items():
                with self.subTest(asset=name):
                    self.assertEqual((output / name).read_bytes(), original)

            sitemap = ElementTree.parse(output / "sitemap.xml")
            urls = {entry.text for entry in sitemap.findall(".//{*}loc")}
            self.assertIn("https://jtenniswood.github.io/espframe/", urls)
            self.assertIn("https://jtenniswood.github.io/espframe/install", urls)
            self.assertNotIn("https://jtenniswood.github.io/espframe/immich-photo-frame", urls)
            not_found = (output / "404.html").read_text(encoding="utf-8")
            self.assertIn('href="https://espframe.com/"', not_found)
            self.assertNotIn("window.location.replace", not_found)

            with self.assertRaises(FileExistsError):
                stage_pages(public, output)


if __name__ == "__main__":
    unittest.main()
