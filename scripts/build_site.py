"""Build the website: the README, the two behaviours' pages, CHANGES.md, the two manuals, the
installer and script loader pages, and the packages.

    python3 scripts/build_site.py [--output _site] [--packages release]

Needs markdown-it-py (pip install markdown-it-py). site.json, at the top of the tree, names
the repository and the site's address. --packages is the directory scripts/build_release.py
wrote: the site serves the two packages from packages/, and the build stops unless both are
there and equal to the published ones (build_release.py's sha256s).

Every link the site makes to itself is relative, so the same files work at any address and
under any path: maj7.ch serves them under /piano-m-custom/. Links to the site's own address
become relative too; links to the source go to the repository on GitHub. A link to a file
that does not exist stops the build.

Every page loads maj7.ch's shared stylesheet and header script by their full addresses, starts
with <maj7-header> (the site's header, and the page's breadcrumbs) and ends with <maj7-footer>.
"""
import argparse
import hashlib
import html
import json
import posixpath
import re
import shutil
import sys
from pathlib import Path

from markdown_it import MarkdownIt

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from build_release import RELEASES, package_name  # noqa: E402  (version, ..., package sha256)

# Every page is a directory's index.html, linked as 'dir/': static hosts that hide '.html'
# (Cloudflare redirects /x.html to /x) then serve each link with 200.
PAGES = {"README.md": "index.html", "STOCK.md": "stock/index.html", "NEW.md": "new/index.html",
         "CHANGES.md": "changes/index.html",
         "docs/manual/README.md": "docs/manual/index.html",
         "docs/script-manual/README.md": "docs/script-manual/index.html"}
COPY = {"docs/manual/img/": (), "docs/script-manual/img/": (),
        "web/installer/": ("README.md", "package.json", "test/")}
# The product's own tabs, under the site's header. web/installer/index.html and
# web/installer/script/index.html have them too.
NAV = [("", "Overview"), ("stock/", "Stock behaviour"), ("new/", "New behaviour"),
       ("web/installer/", "Installer"), ("changes/", "Changes")]
# Pages under a tab: their tab, and their name in the breadcrumbs. The tab is marked
# aria-current="true" on them, "page" being the page itself. web/installer/script/ (the
# script loader, under Stock behaviour) is written by hand the same way.
UNDER = {"docs/script-manual/": ("stock/", "Script manual"), "docs/manual/": ("new/", "Manual")}
PRODUCT = "ROLI Piano M"  # its name in the breadcrumbs: maj7.ch's project registry
PROJECT = "piano-m-custom"  # its id there
PACKAGES = "packages/"  # where the site serves the packages
PACKAGE_SHA256 = {package_name(r[0]): r[-1] for r in RELEASES}

# maj7.ch's shared look (colours, fonts and base styles as --maj7-* variables) and its header
# and footer elements. Always their full addresses, since a copy of the site may be served
# anywhere; never with integrity=, since the files change in place. The script is a classic
# one in <head>, so the header renders with the page. STYLE below comes after the stylesheet.
MAJ7_CSS = "https://maj7.ch/maj7.css"
MAJ7_JS = "https://maj7.ch/maj7.js"

# <body> spans the window, for maj7.ch's header and footer. .page is maj7.ch's site column, the
# header's (--maj7-page-width and --maj7-page-gutter, from maj7.css; the fallbacks are their
# values), so the tabs and the text start at the brand's and the breadcrumbs' left edge. The
# tabs and the footer line span it; <main>, the reading column, stays at 52rem, left-aligned.
# The tabs look the same in every product on maj7.ch.
STYLE = """
  body { margin: 0; }
  .page { max-width: var(--maj7-page-width, 1536px); margin: 0 auto; box-sizing: border-box;
          padding: 0 var(--maj7-page-gutter, clamp(16px, 4vw, 48px)) 3rem; font-size: 17px; line-height: 1.6; }
  .page > main { max-width: 52rem; padding-top: 8px; }
  .tabs { display: flex; flex-wrap: wrap; gap: 0 1.4rem; padding: 14px 0 0; font-family: var(--maj7-sans);
          font-size: 15px; line-height: 1.5; letter-spacing: 0.02em;
          border-bottom: 1px solid color-mix(in srgb, var(--maj7-muted) 30%, transparent); }
  .tabs a { color: var(--maj7-text); text-decoration: none; padding-bottom: 10px;
            border-bottom: 2px solid transparent; margin-bottom: -1px; }
  .tabs a:hover { color: var(--maj7-ink); }
  .tabs a[aria-current] { color: var(--maj7-accent); border-bottom-color: var(--maj7-accent); }
  .page a:hover { text-decoration-color: var(--maj7-accent); }
  h1 { font-family: var(--maj7-serif); font-style: italic; font-weight: 400; font-size: 2.2rem; line-height: 1.2;
       margin: 1.6rem 0 0.8rem; }
  h2 { font-size: 1.4rem; line-height: 1.3; margin-top: 2.4rem; }
  h3 { font-size: 1.15rem; margin-top: 1.8rem; }
  img { max-width: 100%; height: auto; border-radius: 6px; }
  table { border-collapse: collapse; margin: 1rem 0; display: block; overflow-x: auto; }
  th, td { border: 1px solid color-mix(in srgb, var(--maj7-muted) 30%, transparent); padding: 0.35rem 0.7rem;
           text-align: left; vertical-align: top; }
  th { font-family: var(--maj7-sans); font-size: 0.9rem; color: var(--maj7-text); background: var(--maj7-bg-low); }
  code { font-size: 0.85em; background: color-mix(in srgb, var(--maj7-muted) 14%, transparent);
         padding: 0.1em 0.35em; border-radius: 3px; overflow-wrap: anywhere; }
  pre { background: var(--maj7-bg-low); border: 1px solid color-mix(in srgb, var(--maj7-muted) 22%, transparent);
        padding: 0.8rem 1rem; border-radius: 6px; overflow-x: auto; }
  pre code { background: none; padding: 0; }
  .page > footer { margin-top: 3rem; padding-top: 1rem; font-family: var(--maj7-sans); font-size: 0.9rem;
           color: var(--maj7-muted); border-top: 1px solid color-mix(in srgb, var(--maj7-muted) 30%, transparent); }
"""

TEMPLATE = """<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="color-scheme" content="dark">
<meta name="generator" content="piano_m_custom scripts/build_site.py">
<title>{title}</title>
<link rel="stylesheet" href="{maj7_css}">
<script src="{maj7_js}"></script>
<style>{style}</style>
</head>
<body>
<maj7-header project="{project}">
{crumbs}
</maj7-header>
<div class="page">
<nav class="tabs" aria-label="{product}">{nav}</nav>
<main>
{body}</main>
<footer>Source and issues: <a href="{repo}">{repo_name}</a></footer>
</div>
<maj7-footer></maj7-footer>
</body>
</html>
"""


class LinkError(Exception):
    pass


def relative(from_page, target):
    """The relative URL from the site file from_page to the site path target ('' or 'x/' for
    a directory's index)."""
    base = posixpath.dirname(from_page) or "."
    if target == "" or target.endswith("/"):
        rel = posixpath.relpath(target.rstrip("/") or ".", base)
        return "./" if rel == "." else rel + "/"
    return posixpath.relpath(target, base)


class Site:
    def __init__(self, root, packages):
        self.root = root
        config = json.loads((root / "site.json").read_text())
        self.repo = config["repo_url"].rstrip("/")
        self.branch = config.get("branch", "main")
        self.urls = [config["site_url"].rstrip("/")]
        m = re.fullmatch(r"https://github\.com/([\w.-]+)/([\w.-]+)", self.repo)
        if m:  # GitHub Pages' address for the repository: there is no such site, so never link it
            self.urls.append(f"https://{m.group(1).lower()}.github.io/{m.group(2)}")
        self.packages = packages  # site path -> the package file to copy there
        self.copied = set()
        for top, skip in COPY.items():
            for f in sorted((root / top).rglob("*")):
                rel = f.relative_to(root).as_posix()
                inner = rel[len(top):]
                if f.is_file() and not any(inner == s or (s.endswith("/") and inner.startswith(s))
                                           for s in skip):
                    self.copied.add(rel)

    def site_path(self, path):
        """The site path for a repository path (directories end in '/'), or None."""
        if path in PAGES:
            page = PAGES[path]
        elif path == "" or path.endswith("/"):
            if path + "README.md" in PAGES or path + "index.html" in self.copied:
                return path
            return None
        elif path in self.copied:
            page = path
        else:
            return None
        # A directory's index is linked as the directory: hosts that hide '.html' redirect it.
        return page[:-len("index.html")] if page == "index.html" or page.endswith("/index.html") else page

    def exists(self, site_path):
        if site_path == "" or site_path.endswith("/"):
            return (site_path + "index.html") in self.copied or (site_path + "index.html") in PAGES.values()
        return site_path in self.copied or site_path in PAGES.values() or site_path in self.packages

    def link(self, source, page, href):
        """The site's URL for a link in the Markdown file source, rendered as the site file page."""
        path, hash_, frag = href.partition("#")
        tail = hash_ + frag
        for url in self.urls:
            if path == url or path.startswith(url + "/"):
                target = path[len(url) + 1:]
                if not self.exists(target):
                    raise LinkError(f"{source}: {href} is the site's address, but the site has no {target!r}")
                return relative(page, target) + tail
        if not path or re.match(r"[a-z][a-z0-9+.-]*:", path):
            return href  # a fragment only, or another site
        if path.startswith("/"):
            raise LinkError(f"{source}: {href} starts at the server's root; use a relative link")
        joined = posixpath.normpath(posixpath.join(posixpath.dirname(source), path))
        joined = "" if joined == "." else joined
        if joined.startswith(".."):
            raise LinkError(f"{source}: {href} leaves the repository")
        if not (self.root / joined).exists():
            raise LinkError(f"{source}: {href} does not exist ({joined or '.'})")
        is_dir = (self.root / joined).is_dir()
        key = joined + "/" if is_dir and joined else joined
        target = self.site_path(key)
        if target is not None:
            return relative(page, target) + tail
        kind = "tree" if is_dir else "blob"
        return f"{self.repo}/{kind}/{self.branch}/{joined}".rstrip("/") + tail


def slug(text, seen):
    base = re.sub(r"[^\w\- ]", "", text.strip().lower()).replace(" ", "-")
    n, s = 0, base
    while s in seen:
        n += 1
        s = f"{base}-{n}"
    seen.add(s)
    return s


def plain(inline):
    return "".join(c.content for c in inline.children or [] if c.type in ("text", "code_inline"))


def render(site, md, source, page):
    tokens = md.parse((site.root / source).read_text())
    title, seen = None, set()
    for i, token in enumerate(tokens):
        if token.type == "heading_open":
            text = plain(tokens[i + 1])
            token.attrSet("id", slug(text, seen))
            if title is None and token.tag == "h1":
                title = text
        if token.type == "inline":
            for child in token.children or []:
                if child.type == "link_open":
                    child.attrSet("href", site.link(source, page, child.attrGet("href")))
                elif child.type == "image":
                    child.attrSet("src", site.link(source, page, child.attrGet("src")))
    body = md.renderer.render(tokens, md.options, {})
    site_name = "ROLI Piano M firmware, inofficial"
    full = site_name if page == "index.html" else f"{title or source} · {site_name}"
    here = page[:-len("index.html")] if page.endswith("index.html") else page
    tab, name = UNDER.get(here, (here, None))  # a page under a tab: that tab, and the page's name
    current = ' aria-current="page"'

    def mark(t):
        return current if t == here else ' aria-current="true"' if t == tab else ""

    nav = " ".join(f'<a href="{html.escape(relative(page, t))}"{mark(t)}>{n}</a>' for t, n in NAV)
    # The breadcrumbs after maj7.ch's own: the product's top page, the tab, then a page under it.
    trail = [("", PRODUCT)] + [(t, n) for t, n in NAV if t and t == tab] + ([(here, name)] if name else [])
    crumbs = "\n".join(f'  <a href="{html.escape(relative(page, t))}"{current if t == here else ""}>'
                       f"{html.escape(n)}</a>" for t, n in trail)
    return TEMPLATE.format(title=html.escape(full), maj7_css=MAJ7_CSS, maj7_js=MAJ7_JS, style=STYLE,
                           project=PROJECT, product=html.escape(PRODUCT), crumbs=crumbs, nav=nav, body=body,
                           repo=html.escape(site.repo), repo_name=html.escape(site.repo.split("://")[1]))


def packages(directory):
    """The site path and file of each published package in directory, checked byte for byte."""
    found = {}
    for name, want in PACKAGE_SHA256.items():
        f = directory / name
        if not f.is_file():
            sys.exit(f"No {f}: give --packages the directory scripts/build_release.py wrote")
        if hashlib.sha256(f.read_bytes()).hexdigest() != want:
            sys.exit(f"{f} is not the published package (sha256 {want[:16]}...)")
        found[PACKAGES + name] = f
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", type=Path, default=ROOT / "_site", help="a new or empty directory")
    parser.add_argument("--packages", type=Path, default=ROOT / "release",
                        help="the directory with the two packages (default: release/, build_release.py's)")
    args = parser.parse_args()
    if args.output.exists() and any(args.output.iterdir()):
        sys.exit(f"{args.output} is not empty")
    site = Site(ROOT, packages(args.packages))
    md = MarkdownIt("commonmark", {"html": False}).enable("table")
    pages = {}
    try:
        for source, page in PAGES.items():
            pages[page] = render(site, md, source, page)
    except LinkError as e:
        sys.exit(f"Broken link: {e}")
    for page, text in pages.items():
        out = args.output / page
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(text)
    copies = {rel: ROOT / rel for rel in site.copied} | site.packages
    for rel, source in sorted(copies.items()):
        out = args.output / rel
        out.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, out)
    print(f"{len(pages)} pages, {len(site.copied)} files and {len(site.packages)} packages into {args.output}")


if __name__ == "__main__":
    main()
