"""Replace the published legacy docs pages with redirects to espframe.com."""

import json
from html import escape
from pathlib import Path
from urllib.parse import quote


SITE_URL = "https://espframe.com/"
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


def write_redirects(docs: Path, dist: Path) -> int:
    if not (dist / "index.html").is_file():
        raise ValueError(f"Docs build output not found: {dist}")

    count = 0
    for page in sorted(dist.rglob("*.html")):
        relative = page.relative_to(dist)
        if relative == Path("404.html") or not (docs / relative.with_suffix(".md")).is_file():
            continue

        route = relative.with_suffix("").as_posix()
        destination = route.removesuffix("index") if relative.name == "index.html" else route
        target = SITE_URL + quote(MOVED_PAGES.get(route, destination))
        anchors = LEGACY_OVERVIEW_ANCHORS if route == "immich-photo-frame" else {}
        page.write_text(redirect_html(target, anchors), encoding="utf-8")
        count += 1

    return count


if __name__ == "__main__":
    site_dir = Path(__file__).resolve().parent
    count = write_redirects(site_dir.parent, site_dir / "dist")
    print(f"Prepared {count} legacy documentation redirects.")
