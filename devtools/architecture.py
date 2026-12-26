#!/usr/bin/env python3
"""Generate cup's architecture page from the code itself.

Two inputs, neither maintained by hand:

- the `module` / `import` declarations of every C++ file under src/libs and
  src/apps: which library imports which, and what each one is made of. Read
  from the sources rather than from a build tree, so both platform backends
  show up although a given host only builds one of them;
- the target graph CMake writes with --graphviz: which library links which
  third-party dependency.

Usage:
    cmake -G Ninja -B build/architecture --graphviz=build/architecture/targets.dot
    python3 devtools/architecture.py build/architecture/targets.dot site/architecture

Needs Graphviz's `dot`. Writes a self-contained index.html to the output
directory. An import that names no known module fails the run: the page is
either complete or not published.
"""
import argparse
import collections
import html
import json
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent

DECLARATION_RE = re.compile(
    r"^[ \t]*(?P<export>export[ \t]+)?(?P<keyword>module|import)[ \t]+(?P<name>[\w.]*(?::[\w.]+)?)[ \t]*;", re.M)

# The standard library's own modules: never part of cup's architecture.
STD_MODULES = {"std", "std.compat"}

Unit = collections.namedtuple("Unit", "path kind partition imports")


class ArchitectureError(Exception):
    pass


def parse_unit(path, text):
    """One C++ file: the kind of module unit it is and the names it imports."""
    kind, module, partition, imports = "source", "", "", []
    for match in DECLARATION_RE.finditer(text):
        name = match["name"]
        if match["keyword"] == "module":
            module, _, partition = name.partition(":")
            if partition:
                kind = "partition"
            else:
                kind = "interface" if match["export"] else "implementation"
        elif name not in STD_MODULES and name not in imports:
            imports.append(name)
    return module, Unit(path, kind, partition, imports)


def read_components(root):
    """Every library and app, by name: {name: [Unit, ...]}."""
    components = {}
    for group in ("libs", "apps"):
        for directory in sorted((root / "src" / group).iterdir()):
            if not directory.is_dir():
                continue
            units = []
            for path in sorted(directory.rglob("*")):
                if path.suffix not in (".cppm", ".cpp"):
                    continue
                relative = path.relative_to(root).as_posix()
                module, unit = parse_unit(relative, path.read_text(encoding="utf-8"))
                if module and module != directory.name:
                    raise ArchitectureError(f"{relative}: module {module} is not named after its directory")
                units.append(unit)
            if units:
                components[directory.name] = units
    if not components:
        raise ArchitectureError(f"no C++ component under {root}/src")
    check_imports(components)
    return components


def check_imports(components):
    for name, units in components.items():
        partitions = {unit.partition for unit in units if unit.partition}
        for unit in units:
            for imported in unit.imports:
                known = imported[1:] in partitions if imported.startswith(":") else imported in components
                if not known:
                    raise ArchitectureError(f"{unit.path}: import {imported} names no module of {name} or src/libs")


def component_imports(units, own_name):
    """The other components these units import, sorted."""
    return sorted({i for unit in units for i in unit.imports if not i.startswith(":") and i != own_name})


def dot(source, output_format):
    return subprocess.run(["dot", f"-T{output_format}"], input=source, check=True,
                          capture_output=True, text=True).stdout


def read_third_party(targets_dot, components):
    """{component: [dependency, ...]} from CMake's --graphviz output.

    A third-party target is recognised by its namespaced name (CURL::libcurl,
    ftxui::ftxui), which is how third_party/CMakeLists.txt's dependencies are
    all linked; cup's own targets have none.
    """
    graph = json.loads(dot(targets_dot.read_text(encoding="utf-8"), "dot_json"))
    labels = {node["_gvid"]: node.get("label", "") for node in graph.get("objects", [])}
    links = collections.defaultdict(set)
    for edge in graph.get("edges", []):
        # A label is the target's name, plus "\n(alias)" for an aliased one.
        owner = labels[edge["tail"]]
        dependency = re.search(r"[\w.+-]+::[\w.+-]+", labels[edge["head"]])
        if owner in components and dependency:
            links[owner].add(dependency[0])
    if not links:
        raise ArchitectureError(f"{targets_dot}: no third-party dependency found, CMake's output changed?")
    return {name: sorted(dependencies) for name, dependencies in links.items()}


def quote(text):
    return json.dumps(text)


def render_graph(lines):
    """An inline <svg>, coloured by the page's CSS through the class names."""
    source = "\n".join([
        "digraph {",
        '  graph [bgcolor=transparent, ranksep=0.6, nodesep=0.35];',
        '  node [shape=box, style=rounded, fontname="Helvetica", fontsize=13, margin="0.18,0.09"];',
        "  edge [arrowsize=0.7];",
        *lines,
        "}"])
    svg = dot(source, "svg")
    svg = svg[svg.index("<svg"):]
    # Graphviz numbers ids from 1 in every graph; several share this page.
    return re.sub(r' id="[^"]*"', "", svg)


def overview_graph(components, third_party):
    lines = []
    for name, units in components.items():
        kind = "app" if units[0].path.startswith("src/apps/") else "library"
        lines.append(f"  {quote(name)} [class={kind}, URL={quote('#' + name)}, tooltip={quote(name)}];")
        lines += [f"  {quote(name)} -> {quote(i)} [class=import];" for i in component_imports(units, name)]
    dependencies = sorted({d for linked in third_party.values() for d in linked})
    lines += [f"  {quote(d)} [class=external, tooltip={quote(d)}];" for d in dependencies]
    lines += [f"  {quote(name)} -> {quote(d)} [class=link, style=dashed];"
              for name, linked in sorted(third_party.items()) for d in linked]
    return render_graph(lines)


def partition_graph(units):
    """How a library's partitions import each other; empty when they don't."""
    edges = [(unit.partition, i[1:]) for unit in units if unit.partition for i in unit.imports if i.startswith(":")]
    if not edges:
        return ""
    lines = [f"  {quote(':' + unit.partition)} [class=library];" for unit in units if unit.partition]
    lines += [f"  {quote(':' + a)} -> {quote(':' + b)} [class=import];" for a, b in edges]
    return f'<div class="graph">{render_graph(lines)}</div>'


def links_to(names):
    return ", ".join(f'<a href="#{html.escape(n)}">{html.escape(n)}</a>' for n in names) or "nothing"


def component_section(name, components, third_party, source_url):
    units = components[name]
    used_by = [other for other in components if name in component_imports(components[other], other)]
    rows = []
    for unit in units:
        path = html.escape(unit.path)
        file_name = html.escape(unit.path.split("/", 3)[-1])
        label = f"partition :{unit.partition}" if unit.partition else unit.kind
        rows.append(f'<tr><td><a href="{html.escape(source_url)}/{path}">{file_name}</a></td>'
                    f"<td>{html.escape(label)}</td>"
                    f"<td>{html.escape(', '.join(unit.imports)) or '—'}</td></tr>")
    external = html.escape(", ".join(third_party.get(name, []))) or "nothing"
    return f"""<section id="{html.escape(name)}">
<h2>{html.escape(name)}</h2>
<dl>
<dt>Imports</dt><dd>{links_to(component_imports(units, name))}</dd>
<dt>Imported by</dt><dd>{links_to(used_by)}</dd>
<dt>Third-party</dt><dd>{external}</dd>
</dl>
{partition_graph(units)}
<div class="table"><table>
<thead><tr><th>File</th><th>Module unit</th><th>Imports</th></tr></thead>
<tbody>
{chr(10).join(rows)}
</tbody></table></div>
</section>"""


PAGE = """<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>cup architecture</title>
<style>
:root { color-scheme: light dark; --bg: #fff; --text: #1d2430; --muted: #5b6575; --line: #d5dae1;
  --library: #e3edfb; --library-line: #3a6fb5; --app: #1f4f8f; --external: #f3f1ea; --external-line: #8a7f5f; }
@media (prefers-color-scheme: dark) { :root { --bg: #14181f; --text: #e4e8ee; --muted: #9aa5b5; --line: #323a47;
  --library: #1d3350; --library-line: #6d9fe0; --app: #3f76bd; --external: #2b2a24; --external-line: #a89c78; } }
body { max-width: 1000px; margin: 0 auto; padding: 24px 16px 64px; background: var(--bg); color: var(--text);
  font: 16px/1.5 Helvetica, Arial, sans-serif; }
a { color: var(--library-line); }
h2 { margin: 48px 0 8px; padding-top: 16px; border-top: 1px solid var(--line); }
p, dt { color: var(--muted); }
dl { display: grid; grid-template-columns: max-content 1fr; gap: 4px 16px; }
dd { margin: 0; }
.graph, .table { overflow-x: auto; margin: 16px 0; }
.graph svg { display: block; margin: 0 auto; }
.overview svg { max-width: 100%; height: auto; min-width: 640px; }
table { width: 100%; border-collapse: collapse; font-size: 14px; }
th, td { padding: 6px 12px 6px 0; border-bottom: 1px solid var(--line); text-align: left; vertical-align: top; }
svg text { fill: var(--text); font-family: Helvetica, Arial, sans-serif; }
svg a { text-decoration: none; }
.node path { fill: var(--library); stroke: var(--library-line); }
.node.app path { fill: var(--app); stroke: var(--app); }
.node.app text { fill: #fff; }
.node.external path { fill: var(--external); stroke: var(--external-line); }
.edge path { stroke: var(--muted); }
.edge polygon { fill: var(--muted); stroke: var(--muted); }
.focus .node, .focus .edge { opacity: .15; }
.focus .on { opacity: 1; }
</style>
</head>
<body>
<h1>cup architecture</h1>
<p>Generated by CI from the sources at <a href="@TREE_URL@">@REVISION@</a>. See also the
<a href="../">coverage report</a>.</p>
<p>A solid arrow goes from a library to one whose module it imports, a dashed one to a third-party dependency it
links. Third-party links are those of a Linux build. Point at a box to isolate its direct dependencies and users;
click it for its files.</p>
<div class="graph overview">@OVERVIEW@</div>
@SECTIONS@
<script>
for (const svg of document.querySelectorAll('.graph svg')) {
  const title = (element) => element.querySelector('title').textContent;
  const nodes = [...svg.querySelectorAll('.node')];
  const edges = [...svg.querySelectorAll('.edge')].map((element) => ({ element, ends: title(element).split('->') }));
  for (const node of nodes) {
    const name = title(node);
    node.addEventListener('mouseenter', () => {
      const near = new Set([name]);
      for (const { element, ends } of edges) {
        const on = ends.includes(name);
        element.classList.toggle('on', on);
        if (on) ends.forEach((end) => near.add(end));
      }
      nodes.forEach((other) => other.classList.toggle('on', near.has(title(other))));
      svg.classList.add('focus');
    });
    node.addEventListener('mouseleave', () => svg.classList.remove('focus'));
  }
}
</script>
</body>
</html>
"""


def render_page(components, third_party, repository_url, revision):
    sections = "\n".join(component_section(name, components, third_party, f"{repository_url}/blob/{revision}")
                         for name in components)
    values = {
        "TREE_URL": html.escape(f"{repository_url}/tree/{revision}"),
        "REVISION": html.escape(revision[:12]),
        "OVERVIEW": overview_graph(components, third_party),
        "SECTIONS": sections,
    }
    return re.sub(r"@([A-Z_]+)@", lambda match: values[match[1]], PAGE)


def main():
    parser = argparse.ArgumentParser(description="Generate cup's architecture page.")
    parser.add_argument("targets_dot", type=pathlib.Path, help="the file cmake --graphviz=<file> wrote")
    parser.add_argument("output", type=pathlib.Path, help="directory to write index.html to")
    parser.add_argument("--repository-url", default="https://github.com/DrHurel/cup")
    parser.add_argument("--revision", default="main", help="commit the source links point at")
    args = parser.parse_args()
    try:
        components = read_components(ROOT)
        third_party = read_third_party(args.targets_dot, components)
    except ArchitectureError as error:
        sys.exit(f"architecture: {error}")
    args.output.mkdir(parents=True, exist_ok=True)
    page = args.output / "index.html"
    page.write_text(render_page(components, third_party, args.repository_url, args.revision), encoding="utf-8")
    print(f"architecture: {len(components)} components -> {page}")


if __name__ == "__main__":
    main()
