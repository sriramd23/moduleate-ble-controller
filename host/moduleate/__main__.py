import argparse
import json
from pathlib import Path
import sqlite3
import sys
import unittest

from .core import load_recipe
from .store import Store


def main(argv=None):
    parser = argparse.ArgumentParser(description="ModuleATE software-only foundation")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("selftest", help="software tests only; no fixture selftest")
    for name in ("run", "qualify"):
        commands.add_parser(name, help="hardware backend not implemented")
    for name in ("simulate", "report", "recover"):
        command = commands.add_parser(name)
        command.add_argument("--db", required=True)
        if name == "simulate":
            command.add_argument("--recipe", required=True)
    args = parser.parse_args(argv)
    if args.command in {"run", "qualify"}:
        print("UNSUPPORTED: real transport, fixture selftest and hardware evidence path are not implemented.", file=sys.stderr)
        return 2
    if args.command == "selftest":
        suite = unittest.defaultTestLoader.discover(str(Path(__file__).resolve().parents[2] / "tests"))
        if suite.countTestCases() == 0:
            print("No tests discovered", file=sys.stderr)
            return 2
        return 0 if unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful() else 1
    store = None
    try:
        recipe = load_recipe(args.recipe) if args.command == "simulate" else None
        if args.command != "simulate" and not Path(args.db).is_file():
            raise ValueError("database does not exist")
        store = Store(args.db)
        if args.command == "simulate":
            run_id = store.start(recipe)
            samples = {str(c["channel"]): c["reference_v"] for c in recipe["channels"]}
            outcome = store.complete(run_id, samples)
            print(json.dumps({"origin": "synthetic", "hardware_verified": False,
                              "run_id": run_id, "simulation_outcome": outcome}))
        elif args.command == "report":
            print(json.dumps({"origin": "synthetic", "hardware_verified": False,
                              "runs": store.report()}, indent=2))
        else:
            print(json.dumps({"origin": "synthetic", "aborted": store.recover()}))
    except (ValueError, OSError, sqlite3.Error) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2
    finally:
        if store is not None:
            store.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
