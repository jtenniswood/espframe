"""Stage legacy docs redirects and public assets for GitHub Pages."""

import argparse
import json
import shutil
from html import escape
from pathlib import Path
from xml.etree import ElementTree


SITE_URL = "https://espframe.com/"
LEGACY_SITE_URL = "https://jtenniswood.github.io/espframe/"
LEGACY_PAGES = (
    "",
    "api-key",
    "backup",
    "c6-recovery",
    "collect-usb-logs",
    "contributing",
    "faq",
    "firmware-update",
    "home-assistant",
    "immich-photo-frame",
    "install",
    "license",
    "manual-setup",
    "partnerships",
    "photo-sources",
    "repository-governance",
    "screen-settings",
    "screen-tone",
    "screens",
    "screens/jc8012p4a1",
    "screens/jc8012p4a1-v1",
    "screens/jc8012p4a1-v2",
    "screens/jc8012p4a1-v3",
    "source-ownership",
    "touch-controls",
    "translations",
    "troubleshooting",
    "usb-flashing",
    "wireguard",
)
UNLISTED_PAGES = {"immich-photo-frame", "repository-governance", "source-ownership"}
MOVED_PAGES = {
    "c6-recovery": "firmware-update",
    "immich-photo-frame": "",
}
LEGACY_OVERVIEW_ANCHORS = {
    "#how-setup-works": "#get-started",
    "#privacy-model": "#privacy",
    "#related-guides": "#get-started",
}


def redirect_html(target: str, anchors: dict[str, str]) -> str:
    href = escape(target, quote=True)
    return f"""<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <title>EspFrame documentation has moved</title>
  <link rel="canonical" href="{href}">
  <script>
    const target = new URL({json.dumps(target)});
    const anchors = new Map(Object.entries({json.dumps(anchors)}));
    target.search = window.location.search;
    target.hash = anchors.get(window.location.hash) ?? window.location.hash;
    window.location.replace(target.href);
  </script>
  <noscript><meta http-equiv="refresh" content="0; url={href}"></noscript>
</head>
<body>
  <p>Continue to the <a href="{href}">EspFrame documentation</a>.</p>
</body>
</html>
"""


def stage_pages(public: Path, output: Path) -> None:
    # The output must be fresh so a deploy cannot include stale firmware assets.
    shutil.copytree(public, output)

    sitemap = ElementTree.Element("urlset", xmlns="http://www.sitemaps.org/schemas/sitemap/0.9")
    for route in LEGACY_PAGES:
        page = output / f"{route or 'index'}.html"
        page.parent.mkdir(parents=True, exist_ok=True)
        target = SITE_URL + MOVED_PAGES.get(route, route)
        anchors = LEGACY_OVERVIEW_ANCHORS if route == "immich-photo-frame" else {}
        page.write_text(redirect_html(target, anchors), encoding="utf-8")
        if route not in UNLISTED_PAGES:
            entry = ElementTree.SubElement(sitemap, "url")
            ElementTree.SubElement(entry, "loc").text = LEGACY_SITE_URL + route

    ElementTree.ElementTree(sitemap).write(output / "sitemap.xml", encoding="utf-8", xml_declaration=True)
    (output / "404.html").write_text(
        f"""<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width,initial-scale=1">
  <title>Page not found | EspFrame</title>
</head>
<body>
  <h1>Page not found</h1>
  <p>The page you're looking for doesn't exist or has moved.</p>
  <p><a href="{SITE_URL}">Browse the EspFrame documentation</a>.</p>
</body>
</html>
""",
        encoding="utf-8",
    )


if __name__ == "__main__":
    site_dir = Path(__file__).resolve().parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=site_dir / "dist")
    args = parser.parse_args()
    stage_pages(site_dir.parent / "public", args.output)
    print(f"Prepared {len(LEGACY_PAGES)} legacy documentation redirects.")
