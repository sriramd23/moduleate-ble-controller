import copy
from contextlib import closing
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import unittest

from host.moduleate.core import load_recipe, recipe_hash, validate_recipe, verdict
from host.moduleate.store import Store

ROOT = Path(__file__).resolve().parents[1]


class RuleTests(unittest.TestCase):
    def test_pass_inclusive_boundary(self):
        self.assertEqual(verdict("1.04", "1", "0.01"), "PASS")

    def test_fail_strict_boundary(self):
        self.assertEqual(verdict("1.06", "1", "0.01"), "RETEST")
        self.assertEqual(verdict("1.060001", "1", "0.01"), "FAIL")

    def test_unknown_bound_is_retest(self):
        self.assertEqual(verdict("1", "1", None), "RETEST")

    def test_unbounded_numeric_encodings_rejected(self):
        for value in ["1e999999999", "9999999", "0.0000000000001", " 1", "01"]:
            with self.subTest(value=value), self.assertRaises(ValueError):
                verdict(value, "1", "0")

    def test_nonfinite_negative_and_nonstring_rejected(self):
        for values in [("NaN", "1", "0"), ("1", "Infinity", "0"),
                       ("1", "1", "-0.01"), (1.0, "1", "0")]:
            with self.subTest(values=values), self.assertRaises(ValueError):
                verdict(*values)


class RecipeTests(unittest.TestCase):
    def setUp(self):
        self.recipe = load_recipe(ROOT / "examples/simulation-recipe.json")

    def test_hash_is_order_independent_for_object_keys(self):
        reversed_keys = dict(reversed(list(self.recipe.items())))
        self.assertEqual(recipe_hash(self.recipe), recipe_hash(reversed_keys))

    def test_hash_changes_with_limit(self):
        other = copy.deepcopy(self.recipe)
        other["channels"][0]["bound_v"] = "0.02"
        self.assertNotEqual(recipe_hash(self.recipe), recipe_hash(other))

    def test_wrong_schema_and_origin(self):
        for field, value in [("schema_version", True), ("schema_version", 2),
                             ("origin", "hardware"), ("profile", "bench-dc-real")]:
            other = copy.deepcopy(self.recipe)
            other[field] = value
            with self.subTest(field=field, value=value), self.assertRaises(ValueError):
                validate_recipe(other)

    def test_missing_extra_duplicate_and_bool_channel(self):
        variants = []
        other = copy.deepcopy(self.recipe)
        other["unknown"] = 1
        variants.append(other)
        other = copy.deepcopy(self.recipe)
        other["channels"].pop()
        variants.append(other)
        for value in [0, True]:
            other = copy.deepcopy(self.recipe)
            other["channels"][1]["channel"] = value
            variants.append(other)
        for other in variants:
            with self.subTest(other=other), self.assertRaises(ValueError):
                validate_recipe(other)

    def test_duplicate_json_keys_rejected(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "bad.json"
            path.write_text('{"schema_version":1,"schema_version":2}', encoding="utf-8")
            with self.assertRaises(ValueError):
                load_recipe(path)

    def test_reference_and_bound_validation(self):
        for field, value in [("reference_v", "3.4"), ("reference_v", "NaN"),
                             ("bound_v", "-0.1"), ("bound_v", False)]:
            other = copy.deepcopy(self.recipe)
            other["channels"][0][field] = value
            with self.subTest(field=field, value=value), self.assertRaises(ValueError):
                validate_recipe(other)


class StoreTests(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        self.path = Path(self.folder.name) / "simulation.db"
        self.store = Store(self.path)
        self.addCleanup(lambda: self.store.close())
        self.recipe = load_recipe(ROOT / "examples/simulation-recipe.json")
        self.observations = {str(c["channel"]): c["reference_v"] for c in self.recipe["channels"]}

    def test_running_is_committed_before_completion(self):
        run = self.store.start(self.recipe)
        with closing(sqlite3.connect(self.path)) as independent:
            self.assertEqual(independent.execute("SELECT state FROM runs WHERE run_id=?", (run,)).fetchone()[0], "RUNNING")

    def test_valid_completion_retains_provenance(self):
        run = self.store.start(self.recipe)
        self.assertEqual(self.store.complete(run, self.observations), "PASS")
        row = self.store.report()[0]
        self.assertEqual(row["origin"], "synthetic")
        self.assertEqual(row["recipe_sha256"], recipe_hash(self.recipe))
        self.assertEqual(row["state"], "COMPLETED")
        self.assertIsNotNone(row["ended_utc"])

    def test_wrong_run_id_cannot_complete(self):
        self.store.start(self.recipe)
        with self.assertRaises(ValueError):
            self.store.complete("wrong-id", self.observations)
        self.assertIsNone(self.store.report()[0]["simulation_outcome"])

    def test_incomplete_and_nonfinite_observations_leave_running(self):
        run = self.store.start(self.recipe)
        for observations in [{"0": "0.66"}, {**self.observations, "1": "NaN"}]:
            with self.subTest(observations=observations), self.assertRaises(ValueError):
                self.store.complete(run, observations)
        self.assertEqual(self.store.report()[0]["state"], "RUNNING")

    def test_unknown_bound_cannot_produce_pass(self):
        self.recipe["channels"][0]["bound_v"] = None
        run = self.store.start(self.recipe)
        self.assertEqual(self.store.complete(run, self.observations), "RETEST")

    def test_detected_mismatch_is_fail(self):
        run = self.store.start(self.recipe)
        self.observations["0"] = "0"
        self.assertEqual(self.store.complete(run, self.observations), "FAIL")

    def test_terminal_result_cannot_be_rewritten(self):
        run = self.store.start(self.recipe)
        self.store.complete(run, self.observations)
        with self.assertRaises(ValueError):
            self.store.complete(run, self.observations)
        with self.assertRaises(ValueError):
            self.store.abort(run, "rewrite")

    def test_abort_is_terminal(self):
        run = self.store.start(self.recipe)
        self.store.abort(run, "injected failure")
        with self.assertRaises(ValueError):
            self.store.complete(run, self.observations)
        self.assertEqual(self.store.report()[0]["state"], "ABORTED")

    def test_report_does_not_recover_running(self):
        self.store.start(self.recipe)
        self.assertEqual(self.store.report()[0]["state"], "RUNNING")
        self.assertEqual(self.store.report()[0]["state"], "RUNNING")

    def test_restart_recovery_only_aborts_unfinished(self):
        self.store.start(self.recipe)
        completed = self.store.start(self.recipe)
        self.store.complete(completed, self.observations)
        self.store.close()
        self.store = Store(self.path)
        self.assertEqual(self.store.recover(), 1)
        self.assertEqual(self.store.recover(), 0)
        self.assertEqual([r["state"] for r in self.store.report()], ["ABORTED", "COMPLETED"])

    def test_failed_final_write_cannot_produce_pass(self):
        run = self.store.start(self.recipe)
        self.store.db.execute("""CREATE TRIGGER inject_write_failure BEFORE UPDATE ON runs
            BEGIN SELECT RAISE(ABORT, 'injected storage failure'); END""")
        self.store.db.commit()
        with self.assertRaises(sqlite3.DatabaseError):
            self.store.complete(run, self.observations)
        self.assertEqual(self.store.report()[0]["state"], "RUNNING")
        self.assertIsNone(self.store.report()[0]["simulation_outcome"])

    def test_foreign_database_is_rejected(self):
        path = Path(self.folder.name) / "foreign.db"
        with closing(sqlite3.connect(path)) as foreign:
            foreign.execute("CREATE TABLE keep_me (value INTEGER)")
        with self.assertRaises(ValueError):
            Store(path)
        with closing(sqlite3.connect(path)) as foreign:
            self.assertEqual(foreign.execute("SELECT name FROM sqlite_master WHERE type='table'").fetchall(), [("keep_me",)])

    def test_hardware_recipe_cannot_enter_ledger(self):
        self.recipe["origin"] = "hardware"
        with self.assertRaises(ValueError):
            self.store.start(self.recipe)
        self.assertEqual(self.store.report(), [])


class CLITests(unittest.TestCase):
    def run_cli(self, *args):
        return subprocess.run([sys.executable, "-m", "host.moduleate", *args],
                              cwd=ROOT, capture_output=True, text=True)

    def test_real_commands_are_blocked(self):
        for command in ["run", "qualify"]:
            result = self.run_cli(command)
            self.assertEqual(result.returncode, 2)
            self.assertIn("UNSUPPORTED", result.stderr)

    def test_simulation_and_report_are_explicit(self):
        with tempfile.TemporaryDirectory() as folder:
            db = str(Path(folder) / "simulation.db")
            result = self.run_cli("simulate", "--db", db, "--recipe", "examples/simulation-recipe.json")
            self.assertEqual(result.returncode, 0, result.stderr)
            payload = json.loads(result.stdout)
            self.assertEqual(payload["origin"], "synthetic")
            self.assertIs(payload["hardware_verified"], False)
            report = self.run_cli("report", "--db", db)
            self.assertEqual(report.returncode, 0, report.stderr)
            self.assertEqual(len(json.loads(report.stdout)["runs"]), 1)

    def test_report_missing_database_does_not_create_it(self):
        with tempfile.TemporaryDirectory() as folder:
            db = Path(folder) / "missing.db"
            result = self.run_cli("report", "--db", str(db))
            self.assertEqual(result.returncode, 2)
            self.assertFalse(db.exists())
