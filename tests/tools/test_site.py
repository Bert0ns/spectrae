"""Tests for the static website in site/."""

from __future__ import annotations

import re
import unittest
from html.parser import HTMLParser
from pathlib import Path

SITE = Path(__file__).resolve().parents[2] / "site"

# Elements whose URL the browser fetches by itself; an <a> only navigates on a click.
LOADING_ATTRIBUTES = ("src", "poster", "srcset", "data")


class _Page(HTMLParser):
    def __init__(self) -> None:
        super().__init__()
        self.ids: set[str] = set()
        self.loaded: list[str] = []
        self.linked: list[str] = []

    def handle_starttag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        values = {name: value or "" for name, value in attrs}
        if "id" in values:
            self.ids.add(values["id"])
        self.loaded += [values[name] for name in LOADING_ATTRIBUTES if name in values]
        if "href" in values:
            if tag == "a":
                self.linked.append(values["href"])
            elif values.get("rel") != "canonical":
                self.loaded.append(values["href"])


class SiteTest(unittest.TestCase):
    def setUp(self) -> None:
        self.page = _Page()
        self.page.feed((SITE / "index.html").read_text(encoding="utf-8"))
        css = (SITE / "style.css").read_text(encoding="utf-8")
        self.loaded = self.page.loaded + re.findall(r'url\("?([^")]+)"?\)', css)

    def assert_local_file(self, url: str) -> None:
        # Relative, so it works from the /spectrae/ subpath and asks no other host.
        self.assertNotRegex(url, r"^([a-z]+:|/)", f"not a relative path: {url}")
        self.assertTrue((SITE / url).is_file(), f"missing: site/{url}")

    def test_everything_the_page_loads_is_a_local_file(self) -> None:
        for url in self.loaded:
            with self.subTest(url=url):
                self.assert_local_file(url)

    def test_links_resolve(self) -> None:
        for url in self.page.linked:
            with self.subTest(url=url):
                if url.startswith("#"):
                    self.assertIn(url[1:], self.page.ids)
                elif not url.startswith("https://"):
                    self.assert_local_file(url)

    def test_downloads_name_no_version(self) -> None:
        for url in self.page.linked:
            self.assertNotRegex(url, r"/releases/(download|tag)/")

    def test_script_fetches_nothing(self) -> None:
        for script in SITE.glob("*.js"):
            source = script.read_text(encoding="utf-8")
            self.assertNotRegex(source, r"https?:|\bfetch\(|XMLHttpRequest|\bimport\b")


if __name__ == "__main__":
    unittest.main()
