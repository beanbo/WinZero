import ctypes
import threading
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "bench"))
import bench

child = Path(sys.argv.pop(1)).absolute()


class HarnessTest(unittest.TestCase):
    def test_control(self):
        self.assertEqual(bench.run_once(child)["status"], "ok")

    def test_negative(self):
        for case, reason in [("exit7", "exit 7"), ("foreign", "identity"), ("incomplete", "t_content"),
                             ("nan", "dpi_scale"), ("empty", "content_pixels"), ("missing", "missing"),
                             ("timeout", "timeout")]:
            with self.subTest(case=case), self.assertRaisesRegex(Exception, reason):
                bench.run_once(child, "--case="+case, 1000)

    def test_api_errors(self):
        for api in ("CreateJobObjectW", "SetInformationJobObject", "CreateProcessW",
                    "AssignProcessToJobObject", "ResumeThread", "WaitForSingleObject",
                    "QueryInformationJobObject", "GetExitCodeProcess"):
            with self.subTest(api=api), patch.object(bench.k32, api, return_value=(
                    0xffffffff if api == "WaitForSingleObject" else 0)), self.assertRaisesRegex(OSError, api.rstrip("W")):
                bench.run_once(child)

    def test_resume_count(self):
        with patch.object(bench.k32, "ResumeThread", return_value=0), self.assertRaisesRegex(OSError, "suspend count 0"):
            bench.run_once(child)
        with patch.object(bench.k32, "ResumeThread", return_value=0xffffffff), self.assertRaisesRegex(OSError, "ResumeThread failed"):
            bench.run_once(child)
        with patch.object(bench.k32, "ResumeThread", return_value=2) as resume, self.assertRaisesRegex(TimeoutError, "previous count 2"):
            bench.run_once(child, timeout_ms=100)
        resume.assert_called_once()

    def test_second_suspension(self):
        # Hold one extra suspension on our own fixture and release it after
        # 150 ms. The harness must wait for the fixture and retain the delay.
        suspend = bench.k32.SuspendThread
        suspend.argtypes = [ctypes.c_void_p]
        suspend.restype = ctypes.c_uint32
        resume = bench.k32.ResumeThread
        timers = []
        def release_one(handle):
            self.assertNotEqual(suspend(handle), 0xffffffff)
            previous = resume(handle)
            timers.append(threading.Timer(.15, resume, args=[handle]))
            timers[-1].start()
            return previous
        try:
            with patch.object(bench.k32, "ResumeThread", side_effect=release_one) as call:
                result = bench.run_once(child)
                call.assert_called_once()
            self.assertGreaterEqual(result["resume_previous_count"], 2)
            self.assertGreater(result["wall_ms"], 120)
            self.assertEqual(result["status"], "ok")
        finally:
            for timer in timers:
                timer.join()

    def test_archives(self):
        with tempfile.TemporaryDirectory() as tmp:
            a, b = [Path(tmp)/name for name in ("a.json", "b.json")]
            for p in (a,b):
                subprocess.check_call([sys.executable,bench.__file__,"run",child,"--runs","2","--out",p])
            result=bench.reports([a,b])
            self.assertEqual(result["scope"],"historical-unpaired")
            self.assertIn("working_set_bytes",result["results"][0]["metrics"])
            for part, key, value in [("environment","dpi",0),("scenario","input","other"),
                                     ("scenario","phase2",True),("environment","machine","other"),
                                     ("scenario","legacy",True),("warm_runs",1,0)]:
                doc=bench.json.loads(a.read_bytes())
                row=doc["results"][0]
                if part=="warm_runs": row[part][key]["pair"]=value
                else: row[part][key]=value
                b.write_text(bench.json.dumps(doc))
                with self.assertRaises(ValueError):
                    bench.reports([a,b])

    def test_cli(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "data.json"
            base = [sys.executable, bench.__file__, "run", child, "--out", out]
            for args in (["--runs", "0"], ["--args=--case=exit7"]):
                self.assertNotEqual(subprocess.call(base + args), 0)
                self.assertFalse(out.exists())
            subprocess.check_call(base + ["--runs", "1"])
            before = out.read_bytes()
            self.assertNotEqual(subprocess.call(base), 0)
            self.assertEqual(out.read_bytes(), before)


if __name__ == "__main__":
    unittest.main()
