"""Versioned simulation ledger. Hardware results are deliberately unsupported."""

from datetime import datetime, timezone
import json
from pathlib import Path
import sqlite3
from uuid import uuid4

from . import __version__
from .core import canonical, number, recipe_hash, verdict

APP_ID = 0x4D415445


def now():
    return datetime.now(timezone.utc).isoformat()


class Store:
    def __init__(self, path):
        Path(path).parent.mkdir(parents=True, exist_ok=True)
        self.db = sqlite3.connect(path)
        self.db.row_factory = sqlite3.Row
        try:
            tables = self.db.execute("SELECT name FROM sqlite_master WHERE type='table'").fetchall()
            version = self.db.execute("PRAGMA user_version").fetchone()[0]
            app_id = self.db.execute("PRAGMA application_id").fetchone()[0]
            if tables or version or app_id:
                if (app_id, version) != (APP_ID, 1):
                    raise ValueError("unrecognized database; refusing migration")
            else:
                with self.db:
                    self.db.execute("""CREATE TABLE runs (
                        run_id TEXT PRIMARY KEY,
                        origin TEXT NOT NULL CHECK(origin='synthetic'),
                        state TEXT NOT NULL CHECK(state IN ('RUNNING','COMPLETED','ABORTED')),
                        recipe_json TEXT NOT NULL,
                        recipe_sha256 TEXT NOT NULL,
                        framework_version TEXT NOT NULL,
                        started_utc TEXT NOT NULL,
                        ended_utc TEXT,
                        observations_json TEXT,
                        simulation_outcome TEXT CHECK(simulation_outcome IN ('PASS','FAIL','RETEST')),
                        error TEXT
                    )""")
                    self.db.execute(f"PRAGMA application_id={APP_ID}")
                    self.db.execute("PRAGMA user_version=1")
            self.db.execute("PRAGMA synchronous=FULL")
        except Exception:
            self.db.close()
            raise

    def close(self):
        self.db.close()

    def start(self, recipe):
        encoded = canonical(recipe)
        digest = recipe_hash(recipe)
        run_id = str(uuid4())
        with self.db:
            self.db.execute("""INSERT INTO runs
                (run_id,origin,state,recipe_json,recipe_sha256,framework_version,started_utc)
                VALUES (?, 'synthetic', 'RUNNING', ?, ?, ?, ?)""",
                (run_id, encoded, digest, __version__, now()))
        # Returned only after the RUNNING transaction has committed.
        return run_id

    def complete(self, run_id, observations):
        row = self.db.execute("SELECT * FROM runs WHERE run_id=?", (run_id,)).fetchone()
        if row is None or row["state"] != "RUNNING":
            raise ValueError("unknown or terminal run")
        if not isinstance(observations, dict) or set(observations) != {"0", "1", "2", "3"}:
            raise ValueError("complete four-channel observation required")
        for value in observations.values():
            number(value)
        results = [verdict(observations[str(c["channel"])], c["reference_v"], c["bound_v"])
                   for c in json.loads(row["recipe_json"])["channels"]]
        outcome = "FAIL" if "FAIL" in results else "RETEST" if "RETEST" in results else "PASS"
        with self.db:
            changed = self.db.execute("""UPDATE runs SET state='COMPLETED', ended_utc=?,
                observations_json=?, simulation_outcome=? WHERE run_id=? AND state='RUNNING'""",
                (now(), json.dumps(observations, sort_keys=True), outcome, run_id)).rowcount
            if changed != 1:
                raise ValueError("run changed concurrently")
        return outcome

    def abort(self, run_id, reason):
        if not isinstance(reason, str) or not reason.strip():
            raise ValueError("abort reason required")
        with self.db:
            changed = self.db.execute("""UPDATE runs SET state='ABORTED', ended_utc=?, error=?
                WHERE run_id=? AND state='RUNNING'""", (now(), reason, run_id)).rowcount
            if changed != 1:
                raise ValueError("unknown or terminal run")

    def recover(self):
        # Explicit operator action: never called by opening/reporting a database.
        with self.db:
            count = self.db.execute("""UPDATE runs SET state='ABORTED', ended_utc=?,
                error='unfinished simulation recovered' WHERE state='RUNNING'""", (now(),)).rowcount
        return count

    def report(self):
        return [dict(row) for row in self.db.execute("SELECT * FROM runs ORDER BY started_utc,run_id")]
