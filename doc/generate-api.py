"""Build the API reference and label symbols in Doxygen's navigation tree."""

from pathlib import Path
import re
import subprocess

root = Path(__file__).resolve().parents[1]
subprocess.run(["doxygen", "doc/Doxyfile"], cwd=root, check=True)
html = root / "build/api-docs/html"
labels = {}
for section, label in (("functions", "fn"), ("enums", "enum"), ("typedefs", "type"), ("classes", None)):
    for index in (html / "search").glob(f"{section}_*.js"):
        for target in re.findall(r"""\.\./([\w.-]+\.html(?:#[\w]+)?)['"]""", index.read_text()):
            kind = label
            if kind is None:
                kind = next((k for k in ("struct", "class", "union") if target.startswith(k)), None)
            if kind:
                labels.setdefault(kind, set()).add(target.replace("#", ":"))

# Doxygen gives a sidebar link the same class on every page, including when
# its href is shortened to a fragment on the current page.
with (html / "api-tree.css").open("a") as css:
    for kind, links in sorted(labels.items()):
        selectors = [f'#nav-tree .label a[class="{link}"]::before' for link in sorted(links)]
        css.write(",\n".join(selectors) + ' { content: "' + kind + '"; }\n')
