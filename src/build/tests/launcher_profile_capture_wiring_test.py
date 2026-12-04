"""V319 source-order contract only; never builds/runs a native binary or game."""
from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[1]


def body(source, signature):
    start = source.index("{", source.index(signature))
    depth, end = 1, start + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


class ProfileCaptureWiring(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = (ROOT / "src/launcher/main.cpp").read_text()

    def test_capture_returns_before_all_player_machinery(self):
        main = body(self.source, "int main(int argc, char** argv)")
        selected = body(main, "if (capture.seen)")
        self.assertIn("if (!capture.valid)", selected)
        self.assertIn("return 2;", selected)
        self.assertIn("return result.qualified ? 0 : 1;", selected)
        end = main.index(selected) + len(selected)
        for token in ("ParseArgs(argc, argv)", "BuildProfileReturnArgv(", "Preflight(",
                      "SweepOrphans(", "ReadShaderSelection(", "CreateRestartTicket(", "RunChild("):
            self.assertLess(end, main.index(token))

    def test_exact_module_api_without_implicit_authority(self):
        main = body(self.source, "int main(int argc, char** argv)")
        selected = body(main, "if (capture.seen)")
        self.assertIn("capture.request, capture.request_sha256, capture.output,", selected)
        self.assertIn("capture.timeout_seconds, capture.trust_immutable_bundle", selected)
        self.assertEqual(self.source.count("thps::launcher::CaptureShaderProfile("), 1)
        for forbidden in ("options.", "ReadShaderSelection", "RunChild", "SweepOrphans", "system("):
            self.assertNotIn(forbidden, selected)

    def test_all_six_fields_required_and_no_passthrough(self):
        parser = body(self.source, "ProfileCaptureOptions ParseProfileCaptureArgs(")
        self.assertIn("operation && request && hash && output && timeout && consent", parser)
        self.assertNotIn("passthrough", parser)
        self.assertNotIn("child_args", parser)
        self.assertIn("return result;  // Includes every player option, delimiter and duplicate.", parser)
        self.assertLess(parser.index("IsCaptureOptionFamily(argv[i])"),
                        parser.index("if (!result.seen) return result"))

    def test_capture_family_is_reserved_even_with_negation_or_delimiter(self):
        family = body(self.source, "bool IsCaptureOptionFamily(")
        self.assertIn('starts_with("--launcher-capture")', family)
        self.assertIn('starts_with("--no-launcher-capture")', family)
        parser = body(self.source, "ProfileCaptureOptions ParseProfileCaptureArgs(")
        self.assertNotIn('argument == "--"', parser)

    def test_paths_hash_and_deadline_fail_closed(self):
        path = body(self.source, "bool CanonicalCapturePath(")
        for token in ("value.size() > 4096", "path.is_absolute()", "path.lexically_normal()",
                      'component == "."', 'component == ".."'):
            self.assertIn(token, path)
        parser = body(self.source, "ProfileCaptureOptions ParseProfileCaptureArgs(")
        self.assertIn("value.size() != 64", parser)
        self.assertIn("c >= 'a' && c <= 'f'", parser)
        self.assertIn("value.front() == '0'", parser)
        self.assertIn("seconds < 1 || seconds > 120", parser)

    def test_prepared_selection_still_revalidates_each_player_generation(self):
        main = body(self.source, "int main(int argc, char** argv)")
        self.assertLess(main.index("while (true)"), main.index("ReadShaderSelection("))
        self.assertLess(main.index("ReadShaderSelection("), main.index("CreateRestartTicket("))

    def test_failure_diagnostics_are_bounded_module_classifications(self):
        main = body(self.source, "int main(int argc, char** argv)")
        selected = body(main, "if (capture.seen)")
        self.assertIn("status=%.80s error=%.160s", selected)
        self.assertIn("result.status.c_str(), result.error.c_str()", selected)
        self.assertNotIn("capture.request.c_str()", selected)
        self.assertNotIn("capture.output.c_str()", selected)

    def test_help_names_reserved_operation_exception(self):
        help_text = body(self.source, "void PrintHelp()")
        self.assertIn("reserved --launcher-capture* operation family (at any position)", help_text)


if __name__ == "__main__":
    unittest.main()
