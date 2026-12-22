#!/usr/bin/env python3
"""Turns the contact form on: python3 contact/enable.py <Worker URL>

In one change it gives the page the Worker's address, puts the form in the privacy policy, and
points the README and the notices at it. Until then none of them says that the form exists.
"""

from __future__ import annotations

import datetime
import re
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
FORM_URL = "https://bert0ns.github.io/spectrae/contact/"
ISSUES_URL = "https://github.com/Bert0ns/spectrae/issues"
ENDPOINT = re.compile(r"https://[A-Za-z0-9.-]+(/[A-Za-z0-9._~/-]*)?")

PRIVACY = "site/privacy/index.html"
README_PRIVACY_LINE = (
    "- [Privacy policy](https://bert0ns.github.io/spectrae/privacy/): what the app reads, stores, and sends.\n"
)
# The Android NOTICE.txt is generated, so its template changes with it. The desktop packages
# get theirs from the same template when they are made.
NOTICE_FILES = ("tools/pack/build_notice.py", "hosts/android/app/src/main/assets/licenses/NOTICE.txt")

POLICY_CONTACT = f"""    <p>For questions or requests about privacy, use the <a href="../contact/">contact form</a>, or <a href="{ISSUES_URL}">open an issue on GitHub</a>. Issues are public and need a GitHub account, so do not put personal information in them.</p>

    <h3>The contact form</h3>
    <p>The form collects what you type: your email address, your message, and your name if you give it. They are used only to read your message and answer it.</p>
    <ul>
      <li><strong>Cloudflare</strong> runs the program that receives the form. It processes your IP address and your message on their way through. The program uses the address only to limit how many messages one sender can post, in a count that lasts about a minute, and keeps no log of messages. See the <a href="https://www.cloudflare.com/privacypolicy/">Cloudflare Privacy Policy</a>.</li>
      <li><strong>Resend</strong> delivers the message to the developer by email. It processes it in the United States and keeps the email and its delivery records for 30 days. See the <a href="https://resend.com/legal/privacy-policy">Resend Privacy Policy</a>.</li>
      <li>The developer’s email provider receives the message. It stays in the developer’s mailbox until it has been dealt with. Ask, and it is deleted.</li>
    </ul>
    <p>To keep out spam, your browser does a short calculation before it sends, and a hidden field catches programs that fill in forms. The form sets no cookies and does not track you.</p>"""


def _changes(endpoint: str) -> list[tuple[str, str, str]]:
    """(file, text it holds now, text it will hold)."""
    issue_only = (
        f'    <p>For questions or requests about privacy, <a href="{ISSUES_URL}">open an issue on GitHub</a>. '
        "Issues are public and need a GitHub account, so do not put personal information in them.</p>"
    )
    old_notice = f"open an issue that names it:\n{ISSUES_URL}"
    new_notice = f"name it in a message:\n{FORM_URL}\nor in a public issue:\n{ISSUES_URL}"
    return [
        ("site/contact/index.html", 'data-endpoint=""', f'data-endpoint="{endpoint}"'),
        (PRIVACY, "has no analytics or forms, and loads nothing from other sites.",
         'has no analytics, and loads nothing from other sites. Its one form is on the '
         '<a href="../contact/">contact page</a>; see <a href="#contact">Contact</a>.'),
        (PRIVACY, issue_only, POLICY_CONTACT),
        ("README.md", README_PRIVACY_LINE,
         README_PRIVACY_LINE
         + f"- [Contact]({FORM_URL}): write to the maintainer privately, or [open a GitHub issue]({ISSUES_URL}).\n"),
        ("assets/NOTICE.md", f"[open an issue]({ISSUES_URL}) that names it.",
         f"name it through the [contact form]({FORM_URL}) or in a [GitHub issue]({ISSUES_URL})."),
        *[(path, old_notice, new_notice) for path in NOTICE_FILES],
    ]


def enable(endpoint: str, root: Path = REPO_ROOT, today: datetime.date | None = None) -> None:
    """Makes every change, or none when the endpoint or one of the files is not as expected."""
    if not ENDPOINT.fullmatch(endpoint):
        raise ValueError(f"not a plain https:// address: {endpoint}")
    today = today or datetime.date.today()
    texts: dict[str, str] = {}
    for path, old, new in _changes(endpoint):
        text = texts.get(path) or (root / path).read_text(encoding="utf-8")
        if text.count(old) != 1:
            raise ValueError(f"{path} does not hold the expected text once (already enabled?): {old[:60]!r}")
        texts[path] = text.replace(old, new)
    texts[PRIVACY], dates = re.subn(
        r"Last updated: [^<]+", f"Last updated: {today.day} {today:%B %Y}", texts[PRIVACY]
    )
    if dates != 1:
        raise ValueError(f"{PRIVACY} does not hold one 'Last updated:' date")
    for path, text in texts.items():
        (root / path).write_text(text, encoding="utf-8", newline="\n")


def main(argv: list[str]) -> int:
    if len(argv) != 1:
        print("usage: python3 contact/enable.py https://<worker address>", file=sys.stderr)
        return 2
    try:
        enable(argv[0].rstrip("/"))
    except ValueError as error:
        print(f"nothing changed: {error}", file=sys.stderr)
        return 1
    print("contact form enabled: test it (contact/README.md), then commit and open a pull request")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
