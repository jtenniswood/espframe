#!/usr/bin/env python3
"""Check the generated redirects and preserve the build's non-docs files."""

import runpy
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory


ROOT = Path(__file__).resolve().parents[1]
write_redirects = runpy.run_path(str(ROOT / "docs/.vitepress/legacy-redirects.py"))["write_redirects"]


class LegacyRedirectTests(unittest.TestCase):
    def test_redirects_docs_and_preserves_device_files(self):
        with TemporaryDirectory() as temp:
            root = Path(temp)
            docs, dist = root / "docs", root / "dist"
            routes = {
                "index": "",
                "install": "install",
                "screens/jc8012p4a1-v2": "screens/jc8012p4a1-v2",
                "immich-photo-frame": "",
                "c6-recovery": "firmware-update",
            }
            untouched = {
                "404.html": "custom 404",
                "public-page.html": "public HTML",
                "firmware/manifest.json": '{"version":"stable"}',
                "native-preview/index.json": '{"version":"preview"}',
                "native-stable/index.json": '{"version":"native"}',
                "webserver/app.js": "device JavaScript",
            }
            for route in [*routes, "404"]:
                source = docs / f"{route}.md"
                source.parent.mkdir(parents=True, exist_ok=True)
                source.write_text("Original docs", encoding="utf-8")
            for name, original in {**{f"{route}.html": "Old HTML" for route in routes}, **untouched}.items():
                page = dist / name
                page.parent.mkdir(parents=True, exist_ok=True)
                page.write_text(original, encoding="utf-8")

            self.assertEqual(write_redirects(docs, dist), len(routes))

            for route, target in routes.items():
                with self.subTest(route=route):
                    html = (dist / f"{route}.html").read_text(encoding="utf-8")
                    self.assertIn(f'rel="canonical" href="https://espframe.com/{target}"', html)
                    self.assertIn("window.location.replace(target.href)", html)
                    self.assertIn("target.search = window.location.search", html)
                    self.assertIn("<noscript><meta http-equiv=\"refresh\"", html)
            old_overview = (dist / "immich-photo-frame.html").read_text(encoding="utf-8")
            self.assertIn('"#privacy-model": "#privacy"', old_overview)
            for name, original in untouched.items():
                with self.subTest(asset=name):
                    self.assertEqual((dist / name).read_text(encoding="utf-8"), original)


if __name__ == "__main__":
    unittest.main()
