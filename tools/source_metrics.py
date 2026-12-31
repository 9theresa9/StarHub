"""Offline source inventory. Requires tree-sitter 0.25.2 and tree-sitter-cpp 0.23.4."""
from collections import Counter
import argparse
import io
import json
from pathlib import Path
import re
import subprocess
import tarfile

from tree_sitter import Language, Parser
import tree_sitter_cpp


def sources(ref, tests):
    paths = ["Project", "main.cpp"] + (["tests"] if tests else [])
    if ref:
        archive = subprocess.check_output(["git", "archive", "--format=tar", ref, *paths])
        with tarfile.open(fileobj=io.BytesIO(archive)) as files:
            for member in files:
                if member.isfile() and member.name.endswith((".cpp", ".hpp")):
                    yield member.name, files.extractfile(member).read()
    else:
        for name in paths:
            root = Path(name)
            for path in sorted(root.rglob("*")) if root.is_dir() else [root]:
                if path.suffix in (".cpp", ".hpp"):
                    yield str(path), path.read_bytes()


def walk(node):
    stack = [node]
    while stack:
        current = stack.pop()
        yield current
        stack.extend(reversed(current.named_children))


def inventory(ref, tests):
    parser = Parser(Language(tree_sitter_cpp.language()))
    kinds = {"if_statement", "for_statement", "for_range_loop", "while_statement",
             "do_statement", "case_statement", "conditional_expression", "catch_clause"}
    totals = Counter()
    bodies = Counter()
    ranking = []
    for name, source in sources(ref, tests):
        totals["files"] += 1
        totals["lines"] += len(source.splitlines())
        # This grammar cannot parse header names in __has_include. Keep both branches.
        data = re.sub(rb"#if __has_include\(<[^>]+>\)", b"#if 1", source)
        # The historic Com routine uses a functional cast that the grammar misreads.
        data = data.replace(b"unsigned(bytes[pos / 8])", b"static_cast<unsigned>(bytes[pos / 8])")
        root = parser.parse(data).root_node
        if root.has_error:
            errors = [n.start_point.row + 1 for n in walk(root) if n.is_error or n.is_missing]
            raise ValueError(f"{name} syntax tree incomplete near {errors[:8]}")
        for node in walk(root):
            if node.type != "function_definition":
                continue
            body = node.child_by_field_name("body")
            if body is None:
                continue
            totals["definitions"] += 1
            lines = body.end_point.row - body.start_point.row + 1
            branches = sum(n.type in kinds for n in walk(body))
            ranking.append((branches, lines, name, node.start_point.row + 1))
            if lines >= 10:
                bodies[body.text] += 1
    return dict(ref=ref or "worktree", tests=tests, **totals,
                extra_identical_bodies=sum(n - 1 for n in bodies.values()),
                most_branches=[dict(file=name, line=line, body_lines=lines, branches=branches)
                               for branches, lines, name, line in sorted(ranking, reverse=True)[:5]])


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--ref", help="trusted Git revision, defaults to the current working tree")
    cli.add_argument("--tests", action="store_true", help="include test sources")
    options = cli.parse_args()
    print(json.dumps(inventory(options.ref, options.tests)))
