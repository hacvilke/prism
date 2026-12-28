"""Command line entry point:  python -m prism <command> [args]"""

from __future__ import annotations

import argparse
import os
import sys
import time

from .lexer import PrismSyntaxError
from .parser import parse
from .runtime import PrismRuntimeError, Runtime


def cmd_run(args) -> int:
    path = args.file
    try:
        source = open(path, "r", encoding="utf-8").read()
    except OSError as exc:
        print(f"prism: {exc}", file=sys.stderr)
        return 2
    try:
        program = parse(source, source_name=path)
    except PrismSyntaxError as exc:
        print(f"{path}: syntax error: {exc}", file=sys.stderr)
        return 1
    # obj() paths resolve relative to the script, so examples are portable
    base_dir = args.base_dir if args.base_dir is not None else (os.path.dirname(os.path.abspath(path)) or ".")
    rt = Runtime(program, base_dir=base_dir, echo=not args.quiet)
    t0 = time.time()
    try:
        rt.run()
    except PrismRuntimeError as exc:
        print(f"{path}: runtime error: {exc}", file=sys.stderr)
        return 1
    if args.quiet:
        print(f"{path}: ok in {time.time() - t0:.2f}s, {len(rt.renders)} render(s)")
    return 0


def cmd_check(args) -> int:
    path = args.file
    source = open(path, "r", encoding="utf-8").read()
    try:
        program = parse(source, source_name=path)
    except PrismSyntaxError as exc:
        print(f"{path}: syntax error: {exc}", file=sys.stderr)
        return 1
    print(f"{path}: parsed {len(program.statements)} statements, no syntax errors")
    return 0


def cmd_ast(args) -> int:
    path = args.file
    program = parse(open(path, "r", encoding="utf-8").read(), source_name=path)
    for stmt in program.statements:
        print(stmt)
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(prog="prism", description="PRISM: optimize 3D objects, then render them.")
    sub = ap.add_subparsers(dest="command", required=True)

    run = sub.add_parser("run", help="execute a .prism file")
    run.add_argument("file")
    run.add_argument("-q", "--quiet", action="store_true", help="only print errors and a one-line summary")
    run.add_argument("--base-dir", default=None, help="directory used to resolve obj() paths")
    run.set_defaults(func=cmd_run)

    check = sub.add_parser("check", help="parse a .prism file without executing it")
    check.add_argument("file")
    check.set_defaults(func=cmd_check)

    ast = sub.add_parser("ast", help="dump the parsed AST")
    ast.add_argument("file")
    ast.set_defaults(func=cmd_ast)

    args = ap.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
