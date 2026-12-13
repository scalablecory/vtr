import json
import pathlib
import subprocess
import sys
import tempfile
import unittest
from render_integrity import (directory_lease, prepare_directory, describe_record,
                              verify_completed, atomic_json, discard_uncommitted)
from validation import CONFIG_FIELDS, LEGACY_CONTROL_DEFAULTS


class RenderIntegrity(unittest.TestCase):
    def setUp(self):
        self.temporary=tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root=pathlib.Path(self.temporary.name)
        self.identity={"renderer_sha256":"a"*64,"source_requests_sha256":"b"*64,"contract":2,"case_ids":[0]}
        self.request={key:0 for key in CONFIG_FIELDS}
        self.request.update(LEGACY_CONTROL_DEFAULTS)
        self.request.update(id=0,rate=10000,channels=1,stages=1,event="none",engine="band",
                            group="linked",signal="tone",bypass="track",analysis_frames=4)

    def write_case(self):
        c={**self.request,"metadata_schema":2,"prepared":True,"fault":None,"settled_override":True,
           "settling_time_constants":40,"closure_pairs_horizon":3,"slowest_time_constant_seconds":0,
           "analysis_start":16,"frames":20}
        (self.root/"case-0.json").write_text(json.dumps(c))
        for suffix,frames,width in (("input.f32",20,4),("output.f32",20,4),("reference.f32",20,4),
                                    ("output.f64",4,8),("gain.f32",4,4)):
            (self.root/f"case-0.{suffix}").write_bytes(bytes(frames*width))

    def test_immutable_provenance_refuses_renderer_or_source_relabelling(self):
        with directory_lease(self.root):
            prepare_directory(self.root,self.identity,{"original":True})
            original=(self.root/"render-provenance.json").read_bytes()
            for key in ("renderer_sha256","source_requests_sha256"):
                changed={**self.identity,key:"c"*64}
                with self.assertRaises(ValueError):prepare_directory(self.root,changed,{})
                self.assertEqual((self.root/"render-provenance.json").read_bytes(),original)
            prepare_directory(self.root,self.identity,{"original":False})
            self.assertEqual((self.root/"render-provenance.json").read_bytes(),original)

    def test_same_length_content_configuration_and_missing_files_cannot_resume(self):
        with directory_lease(self.root):
            ledger=prepare_directory(self.root,self.identity,{})
            self.write_case()
            ledger["cases"]["0"]=describe_record(self.root,self.request)
            atomic_json(self.root/"render-ledger.json",ledger)
            self.assertTrue(verify_completed(self.root,self.request,ledger))
            path=self.root/"case-0.output.f32";original=path.read_bytes()
            path.write_bytes(b"\x01"+original[1:])
            with self.assertRaises(ValueError):verify_completed(self.root,self.request,ledger)
            path.write_bytes(original)
            request={**self.request,"control_seconds":.02}
            with self.assertRaises(ValueError):verify_completed(self.root,request,ledger)
            path.unlink()
            with self.assertRaises(FileNotFoundError):verify_completed(self.root,self.request,ledger)

    def test_legacy_or_unowned_directories_are_not_adopted(self):
        (self.root/"render-provenance.json").write_text(json.dumps({"renderer_sha256":"old"}))
        original=(self.root/"render-provenance.json").read_bytes()
        with self.assertRaises(ValueError):prepare_directory(self.root,self.identity,{})
        self.assertEqual((self.root/"render-provenance.json").read_bytes(),original)
        (self.root/"render-provenance.json").unlink()
        (self.root/"notes.txt").write_text("foreign")
        with self.assertRaises(ValueError):prepare_directory(self.root,self.identity,{})
        self.assertFalse((self.root/"render-provenance.json").exists())
        discard_uncommitted(self.root,0)
        self.assertEqual((self.root/"notes.txt").read_text(),"foreign")

    def test_corrupted_ledger_identity_is_rejected(self):
        with directory_lease(self.root):
            ledger=prepare_directory(self.root,self.identity,{})
            ledger["identity_sha256"]="changed"
            atomic_json(self.root/"render-ledger.json",ledger)
            with self.assertRaises(ValueError):prepare_directory(self.root,self.identity,{})

    def test_schema_two_completion_requires_every_effective_control(self):
        with directory_lease(self.root):
            prepare_directory(self.root,self.identity,{})
            self.write_case()
            path=self.root/"case-0.json";original=json.loads(path.read_text())
            for key in (*LEGACY_CONTROL_DEFAULTS,"bypass"):
                missing=dict(original);del missing[key];path.write_text(json.dumps(missing))
                with self.assertRaises(ValueError):describe_record(self.root,self.request)

    def test_directory_cannot_have_two_owners(self):
        with directory_lease(self.root):
            with self.assertRaises(RuntimeError):
                with directory_lease(self.root):pass

    def test_surviving_child_retains_lease_after_parent_descriptor_closes(self):
        child=None
        try:
            with directory_lease(self.root) as descriptor:
                child=subprocess.Popen([sys.executable,"-c","import sys;sys.stdin.buffer.read(1)"],
                                       stdin=subprocess.PIPE,pass_fds=(descriptor,))
            with self.assertRaises(RuntimeError):
                with directory_lease(self.root):pass
            child.communicate(input=b"x",timeout=10)
            self.assertEqual(child.returncode,0)
            with directory_lease(self.root):pass
        finally:
            if child is not None and child.poll() is None:
                child.kill();child.communicate(timeout=10)


if __name__=="__main__":unittest.main()
