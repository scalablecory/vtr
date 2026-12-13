import copy
import unittest
from validation import build_manifest, check_matrix, measured_violations
from validation import richardson_doubling, normalize_config, LEGACY_CONTROL_DEFAULTS, matrix_fingerprint, records_fingerprint, digest


class AcceptanceCalibration(unittest.TestCase):
    def setUp(self):
        from validation import CONFIG_FIELDS
        self.rows = []
        for i, engine in enumerate(("identity", "linear", "clip")):
            row = {key: 0 for key in CONFIG_FIELDS}
            row.update(id=i, engine=engine, event="none", input_sha256=str(i)*64,
                       status="ok", identity_error=0, linear_reference_error=1e-8,bypass="track",metadata_schema=2)
            row.update(LEGACY_CONTROL_DEFAULTS)
            self.rows.append(row)
        self.manifest = build_manifest(self.rows)

    def test_matrix_rejects_omitted_added_duplicate_changed_and_replaced_input(self):
        self.assertFalse(check_matrix(self.rows, self.manifest))
        self.assertTrue(check_matrix(self.rows[:1], self.manifest))
        self.assertTrue(check_matrix(self.rows+[self.rows[0]], self.manifest))
        for key, value in (("level", .7), ("input_sha256", "a"*64), ("engine", "band"),
                           ("control_seconds",.02),("onset_db",4),("onset_width_db",3),("floor_db",-90),("bypass","freeze")):
            changed = copy.deepcopy(self.rows)
            changed[1][key] = value
            self.assertTrue(check_matrix(changed, self.manifest))

    def test_legacy_controls_require_an_explicit_preserved_renderer_interpretation(self):
        row={"id":0}
        with self.assertRaises(ValueError):normalize_config(row)
        frozen=normalize_config(row,{"bypass":"freeze","fixed_controls":LEGACY_CONTROL_DEFAULTS})
        tracked=normalize_config(row,{"bypass":"track","fixed_controls":LEGACY_CONTROL_DEFAULTS})
        self.assertEqual(frozen["bypass"],"freeze")
        self.assertEqual(tracked["bypass"],"track")
        with self.assertRaises(ValueError):normalize_config({"metadata_schema":2,"bypass":"track"})

    def test_legacy_freeze_and_track_records_cannot_be_relabelled_or_mixed(self):
        profiles={};datasets={}
        for mode in ("freeze","track"):
            rows=copy.deepcopy(self.rows)
            for r in rows:
                r.update(bypass=mode,legacy_interpretation=mode,raw_record_sha256=digest([mode,r["id"]]))
            datasets[mode]=rows
            profiles[mode]={"matrix_sha256":matrix_fingerprint(rows),"legacy_records_sha256":records_fingerprint(rows)}
        manifest={**self.manifest,"schema":2,"profiles":profiles}
        for rows in datasets.values():self.assertFalse(check_matrix(rows,manifest))
        wrong=copy.deepcopy(datasets["freeze"])
        for r in wrong:r.update(bypass="track",legacy_interpretation="track")
        self.assertTrue(check_matrix(wrong,manifest))
        mixed=copy.deepcopy(datasets["freeze"]);mixed[0]=datasets["track"][0]
        self.assertTrue(check_matrix(mixed,manifest))

    def test_budget_values_and_missing_calibration_metrics_are_enforced(self):
        budget = {"hard": {"processor_faults_in_valid_matrix": 0, "identity_error": 0,
                           "reenable_error_against_tracked_history": 2e-6},
                  "analysis": {"linear_reference_error": 2e-6}}
        self.assertFalse(measured_violations(self.rows, budget))
        budget["analysis"]["linear_reference_error"] = 0
        self.assertTrue(measured_violations(self.rows, budget))
        changed = copy.deepcopy(self.rows)
        del changed[0]["identity_error"]
        self.assertTrue(measured_violations(changed, budget))
        changed[0]["status"] = "processor_fault"
        self.assertTrue(measured_violations(changed, budget))

    def test_richardson_requires_actual_doubling_pairs(self):
        import numpy as np
        self.assertTrue(np.array_equal(richardson_doubling(np.array([2.,3.]),np.array([1.,2.]),32,16),[3.,4.]))
        for current,previous in ((32,8),(16,1),(128,32)):
            with self.assertRaises(ValueError):
                richardson_doubling(np.array([1.]),np.array([1.]),current,previous)

    def test_native_budget_changes_require_explicit_test_contract_update(self):
        import json
        import pathlib
        from validation import native_budget_contract
        budget=json.loads(pathlib.Path(__file__).with_name("budgets-v2.json").read_text())
        self.assertTrue(native_budget_contract(budget))
        budget["hard"]["meter_rms_relative_error"]=1e-4
        with self.assertRaises(ValueError):native_budget_contract(budget)


if __name__ == "__main__":
    unittest.main()
