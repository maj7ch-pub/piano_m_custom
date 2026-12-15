"""Build the website: the README, CHANGES.md, the manual and the installer page.

    python3 scripts/build_site.py [--output _site]

Needs markdown-it-py (pip install markdown-it-py). site.json, at the top of the tree, names
the repository and the site's address.

Every link the site makes to itself is relative, so the same files work at any address and
under any path: on GitHub Pages, and behind a proxy that serves them under another path.
Links to the site's own address become relative too; links to the source go to the
repository on GitHub. A link to a file that does not exist stops the build.
"""
import argparse
import html
import json
import posixpath
import re
import shutil
import sys
from pathlib import Path

from markdown_it import MarkdownIt

ROOT = Path(__file__).resolve().parents[1]
# Every page is a directory's index.html, linked as 'dir/': static hosts that hide '.html'
# (Cloudflare redirects /x.html to /x) then serve each link with 200, as GitHub Pages does.
PAGES = {"README.md": "index.html", "CHANGES.md": "changes/index.html",
         "docs/manual/README.md": "docs/manual/index.html"}
COPY = {"docs/manual/img/": (), "web/installer/": ("README.md", "package.json", "test/")}
NAV = [("", "Home"), ("web/installer/", "Installer"), ("docs/manual/", "Manual"),
       ("changes/", "Changes")]

# maj7.ch's shared look: colours, fonts and base styles as --maj7-* variables. Always its full
# address, since a copy of the site may be served anywhere; never with integrity=, since the
# file changes in place. STYLE below comes after it and keeps the layout.
MAJ7_CSS = "https://maj7.ch/maj7.css"

STYLE = """
  body { font-size: 17px; line-height: 1.6; max-width: 52rem; margin: 0 auto; padding: 0 1.25rem 3rem; }
  nav { display: flex; gap: 1.4rem; flex-wrap: wrap; padding: 1rem 0; font-family: var(--maj7-sans);
        font-size: 0.95rem; border-bottom: 1px solid color-mix(in srgb, var(--maj7-muted) 30%, transparent); }
  nav a { text-decoration: none; color: var(--maj7-text); }
  nav a:hover { color: var(--maj7-ink); }
  nav a[aria-current=page] { color: var(--maj7-accent); }
  a:hover { text-decoration-color: var(--maj7-accent); }
  h1 { font-size: 2rem; line-height: 1.2; margin: 2rem 0 1rem; }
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
  footer { margin-top: 3rem; padding-top: 1rem; font-family: var(--maj7-sans); font-size: 0.9rem;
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
<style>{style}</style>
</head>
<body>
<nav>{nav}</nav>
<main>
{body}</main>
<footer>Source, packages and issues: <a href="{repo}">{repo_name}</a></footer>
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
    def __init__(self, root):
        self.root = root
        config = json.loads((root / "site.json").read_text())
        self.repo = config["repo_url"].rstrip("/")
        self.branch = config.get("branch", "main")
        self.urls = [config["site_url"].rstrip("/")]
        m = re.fullmatch(r"https://github\.com/([\w.-]+)/([\w.-]+)", self.repo)
        if m:  # GitHub Pages' own address for the repository
            self.urls.append(f"https://{m.group(1).lower()}.github.io/{m.group(2)}")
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
        return site_path in self.copied or site_path in PAGES.values()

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
    site_name = "LUMI Keys firmware, inofficial"
    full = site_name if page == "index.html" else f"{title or source} · {site_name}"
    here = page[:-len("index.html")] if page.endswith("index.html") else page
    current = ' aria-current="page"'
    nav = " ".join(f'<a href="{html.escape(relative(page, t))}"{current if t == here else ""}>{n}</a>'
                   for t, n in NAV)
    return TEMPLATE.format(title=html.escape(full), maj7_css=MAJ7_CSS, style=STYLE, nav=nav, body=body,
                           repo=html.escape(site.repo), repo_name=html.escape(site.repo.split("://")[1]))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", type=Path, default=ROOT / "_site", help="a new or empty directory")
    args = parser.parse_args()
    if args.output.exists() and any(args.output.iterdir()):
        sys.exit(f"{args.output} is not empty")
    site = Site(ROOT)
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
    for rel in sorted(site.copied):
        out = args.output / rel
        out.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / rel, out)
    print(f"{len(pages)} pages and {len(site.copied)} files into {args.output}")


if __name__ == "__main__":
    main()
