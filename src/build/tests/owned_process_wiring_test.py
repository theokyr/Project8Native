"""Read-only extraction/ownership wiring, no process or native code execution."""
from pathlib import Path
import unittest


SOURCE = Path(__file__).resolve().parents[1] / "src/launcher"


def body(source, signature):
    start = source.index("{", source.index(signature))
    end, depth = start + 1, 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


class OwnedProcessWiring(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.capture = (SOURCE / "shader_profile_capture.cpp").read_text()
        cls.runner = (SOURCE / "owned_process.cpp").read_text()
        cls.header = (SOURCE / "owned_process.h").read_text()

    def test_capture_has_only_shared_runner_no_duplicate_lifecycle(self):
        self.assertEqual(self.capture.count("internal::RunOwnedProcess("), 1)
        for token in ("::fork(", "waitpid(", "waitid(", "::kill(", "setsid(", "class CaptureSignals"):
            self.assertNotIn(token, self.capture)
        self.assertIn("using Process = internal::OwnedProcessResult;", self.capture)
        self.assertIn("throw Failure{failure.message}", self.capture)

    def test_capture_preserves_all_four_file_limits_and_wire_gates(self):
        wrapper = body(self.capture, "Process Run(")
        for token in ('directory/"run.log",kLog', 'directory/"stdio.log",kLog',
                      'directory/"profile.json",65536', 'directory/"child-exit.json",512'):
            self.assertIn(token, wrapper)
        self.assertIn("argv,r.env", wrapper)
        self.assertIn("std::filesystem::path(r.pins[0].first).parent_path()", wrapper)
        self.assertIn("timeout_seconds>=1&&timeout_seconds<=120", self.capture)
        self.assertIn('thp8.shader-profile-preparation/v1', self.capture)
        self.assertIn("process.has_code&&process.returncode==0&&!process.cleanup&&!process.leftovers", self.capture)

    def test_single_flight_and_stdio_bound_precede_fork(self):
        shared = body(self.runner, "OwnedProcessResult RunOwnedProcess(")
        self.assertIn("static std::atomic_flag active=ATOMIC_FLAG_INIT", shared)
        self.assertLess(shared.index("active.test_and_set()"), shared.index("Validate("))
        self.assertLess(shared.index("Validate("), shared.index("RunLinux("))
        validation = body(self.runner, "void Validate(")
        self.assertIn('Require(stdio_bounded,"worker stdio limit required")', validation)
        self.assertIn("unique.insert(limit.path).second", validation)
        self.assertIn("timeout>=1&&timeout<=3600", validation)

    def test_child_has_only_prepared_syscall_inputs(self):
        run = body(self.runner, "Process RunLinux(")
        fork = run.index("::fork()")
        for token in ("std::vector<char*> args", "std::vector<std::string> envstrings",
                      "working_directory.string()", "F_DUPFD_CLOEXEC,3"):
            self.assertLess(run.index(token), fork)
        child = body(run, "if(pid==0)")
        for token in ("signals.Child()", "setsid()", "chdir(cwd.c_str())", "umask(0077)",
                      "dup2(input.value,0)", "SYS_close_range", "execve(args[0],args.data(),env.data())"):
            self.assertIn(token, child)
        for token in ("std::vector", "std::string", "new ", "malloc(", "setenv("):
            self.assertNotIn(token, child)

    def test_cleanup_retains_leader_and_has_no_post_reap_discovery(self):
        run = body(self.runner, "Process RunLinux(")
        self.assertIn("WEXITED|WNOHANG|WNOWAIT", self.runner)
        self.assertIn('if(Ended(pid)<0){p.status="ownership_or_reap_failed";return finish();}\n      if(::kill(-pid,signal)', run)
        self.assertIn('if(Ended(pid)<0){p.status="ownership_or_reap_failed";return finish();}\n      if(::kill(pid,signal)', run)
        after = run[run.index("waitpid("):]
        for token in ("Members(", "Ended(", "::kill("):
            self.assertNotIn(token, after)

    def test_monitor_remains_inside_owned_exception_cleanup(self):
        run = body(self.runner, "Process RunLinux(")
        monitor = run.index("Oversized(limits)")
        self.assertLess(run.index("try {"), monitor)
        self.assertLess(monitor, run.index('catch(...){p.status="supervision_error";}'))
        self.assertIn('if(errno==ENOENT)continue;', self.runner)
        self.assertIn("!S_ISREG(s.st_mode)", self.runner)

    def test_cancellation_and_exclusive_reaping_contract_preserved(self):
        self.assertIn("action.sa_handler==SIG_DFL", self.runner)
        self.assertIn("!(action.sa_flags&SA_NOCLDWAIT)", self.runner)
        self.assertIn('if(signals.Cancelled()){p.status="cancelled";break;}', self.runner)
        self.assertIn("signals.Finish(p)", self.runner)
        self.assertIn("single-flight", self.header)
        self.assertIn("exclusive child", self.header)


if __name__ == "__main__":
    unittest.main()
