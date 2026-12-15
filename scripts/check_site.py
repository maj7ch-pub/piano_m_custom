"""Check that the website works under any path: in the built files, or as served.

    python3 scripts/check_site.py _site
    python3 scripts/check_site.py https://example.org/some/path/

On the built files (scripts/build_site.py), every link and script reference must be
relative and reach a file of the site; a link to a directory must end in '/', a page is
linked as its directory (never as an .html file, which Cloudflare redirects), and a link to
a heading must find it. An absolute link to one of the site's own addresses (site.json,
GitHub Pages' among them) is refused. Links to other sites are not followed.

On a served copy, given its address with the trailing '/', it fetches every page and file
the site reaches, without following redirects, and checks each answers 200 and that no
relative link leaves the given path on the same server (one written out in full, such as
https://maj7.ch/maj7.css, counts as another site's). It also asks for the address without its
trailing '/' and for each directory without its trailing '/': those must redirect to the
same address with the '/', under the same path. This is how to check a proxy that serves
the site under another path.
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
        self.links, self.ids = [], set()

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if attrs.get("id"):
            self.ids.add(attrs["id"])
        if tag in ATTRS and attrs.get(ATTRS[tag]):
            self.links.append(attrs[ATTRS[tag]])


def parse(text):
    p = Links()
    p.feed(text)
    return p


def js_refs(text):
    return [next(g for g in m.groups() if g) for m in JS_REF.finditer(text)]


def check_files(root):
    errors, external, checked = [], set(), 0
    ids, own_urls = {}, own_addresses()
    files = sorted(f.relative_to(root).as_posix() for f in root.rglob("*") if f.is_file())
    for rel in files:
        if rel.endswith(".html"):
            ids[rel] = parse((root / rel).read_text()).ids
    for rel in files:
        if rel.endswith(".html"):
            refs = parse((root / rel).read_text()).links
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
    print(f"{len(files)} files, {checked} references, {len(external)} other sites (not followed)")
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
    errors, seen, queue, dirs, external = [], set(), [base], set(), set()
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
            refs = parse(body.decode("utf-8", "replace")).links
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
          f"{len(external)} links to other sites (not followed)")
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
