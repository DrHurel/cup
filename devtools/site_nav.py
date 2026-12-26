#!/usr/bin/env python3
"""Add the navigation menu shared by every page of the published site.

The site is assembled from pages different tools generate (gcovr's report,
architecture.py's page), so the menu is added once they are all in place
rather than by each generator. To publish a new page, put it in its own
directory of the site and list it in PAGES.

Usage:
    python3 devtools/site_nav.py site

Rewrites the .html files of the site in place; run it once per assembled site.
A listed page that is missing, or a published directory that is not listed,
fails the run: the menu always matches what is published.
"""
import argparse
import html
import os.path
import pathlib
import sys

# Menu label -> directory of the site holding the page's index.html.
PAGES = {
    "Coverage": ".",
    "Architecture": "architecture",
}

# Prefixed class and explicit colours: the menu sits in pages whose own
# stylesheets, light or dark, it must neither affect nor depend on.
STYLE = """<style>
.site-nav { display: flex; flex-wrap: wrap; align-items: center; gap: 4px; margin: 0 0 16px; padding: 8px 12px;
  border-radius: 6px; background: #1f4f8f; font: 15px/1.5 Helvetica, Arial, sans-serif; }
.site-nav strong { margin-right: 12px; color: #fff; }
.site-nav a, .site-nav a:visited { padding: 4px 12px; border-radius: 4px; color: #fff; text-decoration: none; }
.site-nav a:hover { text-decoration: underline; }
.site-nav a:focus-visible { outline: 2px solid #fff; }
.site-nav a[aria-current] { background: #fff; color: #1f4f8f; font-weight: bold; }
</style>
"""


class SiteError(Exception):
    pass


def check_pages(site):
    published = {path.parent.relative_to(site).as_posix() for path in site.glob("*/index.html")}
    if (site / "index.html").is_file():
        published.add(".")
    listed = set(PAGES.values())
    if missing := sorted(listed - published):
        raise SiteError(f"no index.html in {site} for: {', '.join(missing)}")
    if unlisted := sorted(published - listed):
        raise SiteError(f"published but not in the menu's PAGES: {', '.join(unlisted)}")


def menu(page):
    """The menu as seen from `page`, a path relative to the site's root."""
    section = page.parts[0] if len(page.parts) > 1 else "."
    links = []
    for label, directory in PAGES.items():
        target = pathlib.PurePosixPath(directory, "index.html")
        # Relative, so that the menu also works in a downloaded copy.
        href = os.path.relpath(target, page.parent)
        current = ""
        if directory == section:
            # "true" on a page below the section's index, such as a file's coverage.
            current = f' aria-current="{"page" if target == page else "true"}"'
        links.append(f'<a href="{html.escape(href)}"{current}>{html.escape(label)}</a>')
    return f'<nav class="site-nav" aria-label="Site"><strong>cup</strong>{"".join(links)}</nav>\n'


def add_menu(text, page):
    head, head_end, rest = text.partition("</head>")
    before, body, content = rest.partition("<body>")
    if not head_end or not body:
        raise SiteError(f"{page}: no </head> followed by <body>, where does the menu go?")
    return f"{head}{STYLE}{head_end}{before}{body}\n{menu(page)}{content}"


def main():
    parser = argparse.ArgumentParser(description="Add the navigation menu to the published site.")
    parser.add_argument("site", type=pathlib.Path, help="the assembled site's root directory")
    site = parser.parse_args().site
    try:
        check_pages(site)
        paths = sorted(site.rglob("*.html"))
        for path in paths:
            page = pathlib.PurePosixPath(path.relative_to(site).as_posix())
            path.write_text(add_menu(path.read_text(encoding="utf-8"), page), encoding="utf-8")
    except SiteError as error:
        sys.exit(f"site_nav: {error}")
    print(f"site_nav: menu added to {len(paths)} pages of {site}")


if __name__ == "__main__":
    main()
