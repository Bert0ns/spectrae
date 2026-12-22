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


def _parse(path: Path) -> _Page:
    page = _Page()
    page.feed(path.read_text(encoding="utf-8"))
    return page


class SiteTest(unittest.TestCase):
    def setUp(self) -> None:
        self.pages = {path: _parse(path) for path in SITE.rglob("*.html")}

    def assert_local_file(self, base: Path, url: str) -> None:
        # Relative, so it works from the /spectrae/ subpath and asks no other host.
        self.assertNotRegex(url, r"^([a-z]+:|/)", f"not a relative path: {url}")
        target = (base / url).resolve()
        if url.endswith("/"):
            target /= "index.html"
        self.assertTrue(target.is_relative_to(SITE), f"outside site/: {url}")
        self.assertTrue(target.is_file(), f"missing: {url} from {base}")

    def test_everything_a_page_loads_is_a_local_file(self) -> None:
        css = (SITE / "style.css").read_text(encoding="utf-8")
        for url in re.findall(r'url\("?([^")]+)"?\)', css):
            with self.subTest(url=url):
                self.assert_local_file(SITE, url)
        for path, page in self.pages.items():
            for url in page.loaded:
                with self.subTest(page=path, url=url):
                    self.assert_local_file(path.parent, url)

    def test_links_resolve(self) -> None:
        for path, page in self.pages.items():
            for url in page.linked:
                with self.subTest(page=path, url=url):
                    if url.startswith("#"):
                        self.assertIn(url[1:], page.ids)
                    elif not url.startswith("https://"):
                        target, _, anchor = url.partition("#")
                        self.assert_local_file(path.parent, target)
                        if anchor:
                            linked = (path.parent / target).resolve() / "index.html"
                            self.assertIn(anchor, self.pages[linked].ids)

    def test_downloads_name_no_version(self) -> None:
        for page in self.pages.values():
            for url in page.linked:
                self.assertNotRegex(url, r"/releases/(download|tag)/")

    def test_the_app_and_the_home_page_link_to_the_privacy_policy(self) -> None:
        # Released apps and store listings keep this address, so the page may not move.
        header = (SITE.parent / "ui/include/ui/ui_state.hpp").read_text(encoding="utf-8")
        url = "https://bert0ns.github.io/spectrae/privacy/"
        self.assertIn(f'kPrivacyPolicyUrl = "{url}";', header)
        self.assertIn("privacy/", self.pages[SITE / "index.html"].linked)
        self.assertIn(SITE / "privacy/index.html", self.pages)

    def test_scripts_name_no_other_site(self) -> None:
        for script in SITE.glob("*.js"):
            source = script.read_text(encoding="utf-8")
            self.assertNotRegex(source, r"https?:|XMLHttpRequest|\bimport\b")
            # Only the contact form sends anything, and only to the address its page gives.
            fetches = ["fetch(endpoint, {"] if script.name == "contact.js" else []
            self.assertEqual(re.findall(r"\bfetch\(.{0,11}", source), fetches, script.name)

    def test_the_privacy_policy_has_the_contact_form_exactly_when_it_is_on(self) -> None:
        contact = (SITE / "contact/index.html").read_text(encoding="utf-8")
        endpoint = re.search(r'data-endpoint="([^"]*)"', contact)[1]
        policy = (SITE / "privacy/index.html").read_text(encoding="utf-8")
        self.assertIn('<section id="write" aria-labelledby="write-title" hidden>', contact)
        if endpoint:
            self.assertTrue(endpoint.startswith("https://"), endpoint)
        for processor in ("Cloudflare", "Resend"):
            self.assertEqual(processor in policy, bool(endpoint), processor)


if __name__ == "__main__":
    unittest.main()
