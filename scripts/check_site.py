"""Check that the website works under any path: in the built files, or as served.

    python3 scripts/check_site.py _site
    python3 scripts/check_site.py https://example.org/some/path/

On the built files (scripts/build_site.py), every link and script reference must be
relative and reach a file of the site; a link to a directory must end in '/', a page is
linked as its directory (never as an .html file, which Cloudflare redirects), and a link to
a heading must find it. An absolute link to one of the site's own addresses (site.json,
GitHub Pages' among them) is refused. Links to other sites are not followed. The only
scripts and stylesheets from outside the site are maj7.ch's shared ones, by their full
addresses: https://maj7.ch/maj7.css and https://maj7.ch/maj7.js.

On a served copy, given its address with the trailing '/', it fetches every page and file
the site reaches, without following redirects, and checks each answers 200 and that no
relative link leaves the given path on the same server (one written out in full, such as
https://maj7.ch/maj7.css, counts as another site's). It also asks for the address without its
trailing '/' and for each directory without its trailing '/': those must redirect to the
same address with the '/', under the same path. This is how to check a proxy that serves
the site under another path.

Both ways, every page must wear maj7.ch's frame: the stylesheet and the script (a classic
one: no type="module", defer or async) in <head>, <maj7-header project="piano-m-custom"> as
the first element in <body>, holding only the breadcrumbs (links, the last one marked
aria-current="page"), and <maj7-footer> as the last.
"""
from html.parser import HTMLParser
import json
from pathlib import Path
import posixpath
import re
import sys
import urllib.error
import urllib.parse
import urllib.request

ATTRS = {"a": "href", "link": "href", "script": "src", "img": "src", "source": "src",
         "iframe": "src", "form": "action"}
# JavaScript: module imports, and string literals naming a file the page loads.
JS_REF = re.compile(r"""\bfrom\s+["']([^"']+)["']|\bimport\(\s*["']([^"']+)["']|["']([\w./-]+\.(?:js|txt|json|html|svg|png|css))["']""")
# maj7.ch's shared stylesheet and its header and footer script: the only files a page loads
# from outside the site, always by these addresses.
MAJ7_CSS = "https://maj7.ch/maj7.css"
MAJ7_JS = "https://maj7.ch/maj7.js"
PROJECT = "piano-m-custom"  # the project's id in maj7.ch's registry


def own_addresses():
    """The site's addresses from site.json, GitHub Pages' among them: a link to one of these
    from the site would take a reader off the address they came by."""
    config = Path(__file__).resolve().parents[1] / "site.json"
    if not config.exists():
        return []
    config = json.loads(config.read_text())
    urls = [config["site_url"].rstrip("/") + "/"]
    m = re.fullmatch(r"https://github\.com/([\w.-]+)/([\w.-]+)/?", config["repo_url"])
    if m:
        urls.append(f"https://{m.group(1).lower()}.github.io/{m.group(2)}/")
    return urls


def own(url, own_urls):
    return any(url == u.rstrip("/") or url.startswith(u) for u in own_urls)


class Links(HTMLParser):
    def __init__(self):
        super().__init__()
        self.links, self.ids, self.loads = [], set(), []

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if attrs.get("id"):
            self.ids.add(attrs["id"])
        if tag in ATTRS and attrs.get(ATTRS[tag]):
            self.links.append(attrs[ATTRS[tag]])
            if tag == "script" or (tag == "link" and (attrs.get("rel") or "").lower() != "canonical"):
                self.loads.append(attrs[ATTRS[tag]])  # what the page runs or applies


def parse(text):
    p = Links()
    p.feed(text)
    return p


def js_refs(text):
    return [next(g for g in m.groups() if g) for m in JS_REF.finditer(text)]


def outside_loads(page):
    """Scripts and stylesheets a parsed page loads by a full address but maj7.ch's two."""
    return [f"loads {ref} from outside the site; only {MAJ7_CSS} and {MAJ7_JS} may come from outside"
            for ref in page.loads if re.match(r"[a-z][a-z0-9+.-]*:|//", ref) and ref not in (MAJ7_CSS, MAJ7_JS)]


class Frame(HTMLParser):
    """A page's <link>s and <script>s in <head>, and the tags and text in <body>, in order."""

    def __init__(self):
        super().__init__()
        self.where, self.head, self.body = "head", [], []

    def handle_starttag(self, tag, attrs):
        if tag == "body":
            self.where = "body"
        elif self.where == "head" and tag in ("link", "script"):
            self.head.append((tag, dict(attrs)))
        elif self.where == "body":
            self.body.append(("start", tag, dict(attrs)))

    def handle_endtag(self, tag):
        if tag == "body":
            self.where = "after"
        elif self.where == "body":
            self.body.append(("end", tag, {}))

    def handle_data(self, data):
        if self.where == "body" and data.strip():
            self.body.append(("text", data.strip(), {}))


def frame_errors(text):
    """What is missing from maj7.ch's frame on a page: the stylesheet and the classic script in
    <head>, the header first in <body> with the breadcrumbs, the footer last."""
    p = Frame()
    p.feed(text)
    p.close()
    errors = []
    if not any(t == "link" and "stylesheet" in (a.get("rel") or "").lower().split() and a.get("href") == MAJ7_CSS
               for t, a in p.head):
        errors.append(f'no <link rel="stylesheet" href="{MAJ7_CSS}"> in <head>')
    scripts = [a for t, a in p.head if t == "script" and a.get("src") == MAJ7_JS]
    if not scripts:
        errors.append(f'no <script src="{MAJ7_JS}"> in <head>')
    elif any((a.get("type") or "text/javascript").lower() != "text/javascript" or "defer" in a or "async" in a
             for a in scripts):
        errors.append(f"{MAJ7_JS} is not loaded as a classic script (no type=\"module\", defer or async)")
    starts = [i for i, (kind, _, _) in enumerate(p.body) if kind == "start"]
    first = starts[0] if starts else None
    if first is None or p.body[first][1] != "maj7-header":
        errors.append("<body> does not start with <maj7-header>")
    else:
        if p.body[first][2].get("project") != PROJECT:
            errors.append(f'<maj7-header> without project="{PROJECT}"')
        end = next((i for i in range(first, len(p.body)) if p.body[i][:2] == ("end", "maj7-header")), None)
        inside = p.body[first + 1:end] if end is not None else []
        crumbs, depth, other = [], 0, end is None
        for kind, tag, attrs in inside:
            if kind == "start" and tag == "a" and depth == 0:
                crumbs.append(attrs)
                depth = 1
            elif kind == "end" and tag == "a" and depth == 1:
                depth = 0
            elif kind != "text" or depth == 0:
                other = True
        if other:
            errors.append("<maj7-header> holds more than the breadcrumbs, links one after another")
        elif not crumbs:
            errors.append("<maj7-header> has no breadcrumbs")
        elif [i for i, a in enumerate(crumbs) if a.get("aria-current") == "page"] != [len(crumbs) - 1]:
            errors.append('the last breadcrumb, and only it, must have aria-current="page"')
    if not starts or p.body[starts[-1]][1] != "maj7-footer" or p.body[starts[-1] + 1:] != [("end", "maj7-footer", {})]:
        errors.append("<body> does not end with <maj7-footer></maj7-footer>")
    return errors


def check_files(root):
    errors, external, checked = [], set(), 0
    ids, own_urls = {}, own_addresses()
    files = sorted(f.relative_to(root).as_posix() for f in root.rglob("*") if f.is_file())
    for rel in files:
        if rel.endswith(".html"):
            ids[rel] = parse((root / rel).read_text()).ids
    pages = 0
    for rel in files:
        if rel.endswith(".html"):
            text = (root / rel).read_text()
            page = parse(text)
            refs = page.links
            errors += [f"{rel}: {e}" for e in outside_loads(page) + frame_errors(text)]
            pages += 1
        elif rel.endswith(".js"):
            refs = js_refs((root / rel).read_text())
        else:
            continue
        for ref in refs:
            checked += 1
            path, _, frag = ref.partition("#")
            if re.match(r"[a-z][a-z0-9+.-]*:|//", path):
                if own(path, own_urls):
                    errors.append(f"{rel}: {ref} is the site's own address; use a relative link")
                elif path.startswith(("http:", "https:", "//")):
                    external.add(path)
                continue
            if path.startswith("/"):
                errors.append(f"{rel}: {ref} starts at the server's root")
                continue
            target = posixpath.normpath(posixpath.join(posixpath.dirname(rel), path or posixpath.basename(rel)))
            if target.startswith(".."):
                errors.append(f"{rel}: {ref} leaves the site")
                continue
            target = "" if target == "." else target
            if path.endswith(".html"):
                errors.append(f"{rel}: {ref} names an .html file, which hosts that hide '.html' redirect;"
                              " make it a directory's index.html and link the directory")
                continue
            fs = root / target
            if fs.is_dir():
                if path and not path.endswith("/"):
                    errors.append(f"{rel}: {ref} is a directory without its '/' (a redirect)")
                    continue
                target = posixpath.join(target, "index.html")
                fs = root / target
            if not fs.is_file():
                errors.append(f"{rel}: {ref} not found ({target})")
            elif frag and target in ids and frag not in ids[target]:
                errors.append(f"{rel}: {ref}: no id {frag!r} in {target}")
    print(f"{len(files)} files, {checked} references, {len(external)} other sites (not followed); "
          f"maj7.ch's header and footer checked on {pages} pages")
    return errors


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args):
        return None


OPENER = urllib.request.build_opener(NoRedirect)


def fetch(url):
    request = urllib.request.Request(url, headers={"User-Agent": "check_site.py"})
    try:
        with OPENER.open(request, timeout=30) as r:
            return r.status, r.headers, r.read()
    except urllib.error.HTTPError as e:
        return e.code, e.headers, e.read()


def check_served(base):
    errors, seen, queue, dirs, external, pages = [], set(), [base], set(), set(), 0
    origin = urllib.parse.urlsplit(base)
    own_urls = [u for u in own_addresses() if u != base]
    status, headers, _ = fetch(base.rstrip("/"))
    to = urllib.parse.urljoin(base.rstrip("/"), headers.get("Location", ""))
    if status not in (301, 302, 307, 308) or to != base:
        errors.append(f"{base.rstrip('/')}: {status}, Location {headers.get('Location')!r}; want a redirect to {base}")
    while queue:
        url = queue.pop(0)
        if url in seen:
            continue
        seen.add(url)
        status, headers, body = fetch(url)
        if status != 200:
            errors.append(f"{url}: {status} {headers.get('Location') or ''}".rstrip())
            continue
        ctype = headers.get("Content-Type", "")
        if "html" in ctype:
            text = body.decode("utf-8", "replace")
            page = parse(text)
            refs = page.links
            errors += [f"{url}: {e}" for e in outside_loads(page) + frame_errors(text)]
            pages += 1
        elif "javascript" in ctype or url.endswith(".js"):
            refs = js_refs(body.decode("utf-8", "replace"))
        else:
            continue
        for ref in refs:
            target = urllib.parse.urljoin(url, ref)
            parts = urllib.parse.urlsplit(target)
            if parts.scheme not in ("http", "https"):
                continue
            if (parts.scheme, parts.netloc) != (origin.scheme, origin.netloc):
                if own(target, own_urls):
                    errors.append(f"{url}: {ref} goes to the site's other address {target}")
                else:
                    external.add(target)
                continue
            clean = urllib.parse.urlunsplit(parts._replace(fragment=""))
            if not clean.startswith(base):
                if re.match(r"[a-z][a-z0-9+.-]*:", ref):
                    external.add(target)  # written out in full, such as https://maj7.ch/maj7.css
                else:
                    errors.append(f"{url}: {ref} leaves {base} ({clean})")
                continue
            if clean.endswith("/") and clean != base:
                dirs.add(clean)
            queue.append(clean)
    for d in sorted(dirs):
        status, headers, _ = fetch(d.rstrip("/"))
        to = urllib.parse.urljoin(d.rstrip("/"), headers.get("Location", ""))
        if status not in (301, 302, 307, 308) or to != d:
            errors.append(f"{d.rstrip('/')}: {status}, Location {headers.get('Location')!r}; want a redirect to {d}")
    print(f"{len(seen)} addresses fetched, {len(dirs)} directories asked without '/', "
          f"{len(external)} links to other sites (not followed); maj7.ch's header and footer checked on "
          f"{pages} pages")
    return errors


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    where = sys.argv[1]
    if re.match(r"https?://", where):
        if not where.endswith("/"):
            sys.exit("give the address with its trailing '/'")
        errors = check_served(where)
    else:
        errors = check_files(Path(where))
    if errors:
        print(f"{len(errors)} problems:")
        print("\n".join("  " + e for e in errors))
        sys.exit(1)
    print("No problems.")


if __name__ == "__main__":
    main()
