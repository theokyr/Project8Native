// Native translation step: SHA-256, set key, receipt, evaluation, the tool's
// progress protocol, and the session against stub translators (POSIX sh) that
// emit the protocol and each documented exit code: success, kill mid-run, cancel,
// full disk, refusal, a second instance, a CAS conflict, tampered receipts.
//
// The stubs write real files and a real manifest so the session's own checks
// (counts, manifest hash, receipt, reopen) run for real. Scratch lives under
// ~/.cache/project8-native/tmp/ and is removed by path at the end.

#include "../src/native_translation_session.h"
#include "../src/native_translation_set.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;
namespace nt = thps::native_translation;
using thps::NativeTranslationConfig;
using thps::NativeTranslationSession;
using thps::PrepareFailure;
using thps::PrepareState;
using thps::TranslationStatus;

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
  if (condition) return;
  std::cerr << "FAIL: " << message << '\n';
  ++g_failures;
}

std::string Slurp(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void Write(const fs::path& p, const std::string& text) {
  fs::create_directories(p.parent_path());
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out << text;
}

// The stub's behaviour is baked in as MODE. It parses the real argv contract.
std::string StubScript(const std::string& mode, int pairs_sleep_ms = 0) {
  std::string sleeps = pairs_sleep_ms > 0 ? "sleep 0.0" + std::to_string(pairs_sleep_ms / 10) + "\n" : "";
  return R"SH(#!/bin/sh
MODE=)SH" + mode + R"SH(
touch "$(dirname "$0")/ran"
while [ $# -gt 0 ]; do
  case "$1" in
    --game-data) GD=$2; shift 2;;
    --recipe) R=$2; shift 2;;
    --output) OUT=$2; shift 2;;
    --manifest) M=$2; shift 2;;
    --nice) shift 2;;
    --workers) echo "$2" > "$(dirname "$0")/workers"; shift 2;;
    *) echo "result error 1"; exit 1;;
  esac
done
trap 'rm -rf "$OUT"; echo "result cancelled"; exit 5' TERM
[ -f "$GD/FXFILES/MaterialLibrary.bin.xen" ] || { echo "result error 2"; exit 2; }
[ "$MODE" = exit2 ] && { echo "result error 2"; exit 2; }
echo "phase read"; echo "phase generate"; echo "phase translate"
mkdir "$OUT" || { echo "result error 2"; exit 2; }
N=$(( $(wc -l < "$R") - 1 ))
echo "progress 0 $N"
i=0
while [ $i -lt $N ]; do
  for ext in vert.spv frag.spv json abi; do
    printf 'x%s%s' "$i" "$ext" > "$OUT/translated_$(printf %016x $i)_0000000000000000.$ext"
  done
  i=$((i+1))
  echo "progress $i $N"
  )SH" + sleeps + R"SH(
  if [ $i -eq 3 ]; then
    [ "$MODE" = exit3 ] && { rm -rf "$OUT"; echo "result error 3"; exit 3; }
    [ "$MODE" = exit4 ] && { rm -rf "$OUT"; echo "result error 4"; exit 4; }
    [ "$MODE" = sigkill ] && kill -9 $$
    [ "$MODE" = nores ] && exit 0
    # The real tool's write failure: 4 MB into the store (a 2 MB tmpfs in the
    # disk-full test fills; elsewhere it fits), exit 4 when a write fails.
    if [ "$MODE" = fill ]; then
      dd if=/dev/zero of="$OUT/fill" bs=65536 count=64 2>/dev/null || { rm -rf "$OUT"; echo "result error 4"; exit 4; }
      rm -f "$OUT/fill"
    fi
  fi
done
(cd "$OUT" && sha256sum translated_* | awk '{print $2"\t"$1}' | LC_ALL=C sort) > "$M"
SHA=$(sha256sum "$M" | cut -d' ' -f1)
[ "$MODE" = badmanifest ] && SHA=0000000000000000000000000000000000000000000000000000000000000000
echo "result ok pairs=$N files=$((N*4)) bytes=$((N*4*8)) unavailable=0 manifest_sha256=$SHA"
exit 0
)SH";
}

struct Fixture {
  fs::path root;
  fs::path install;  // stands in for the program root
  NativeTranslationConfig config;

  explicit Fixture(const std::string& name, const std::string& mode = "ok", int sleep_ms = 0) {
    root = fs::path(std::getenv("HOME")) / ".cache" / "project8-native" / "tmp" / ("m5-" + name);
    fs::remove_all(root);
    install = root / "install";
    config.store = root / "user" / nt::kStoreDirName;
    config.game_data = install / "game" / "DATA";
    config.recipe = install / "recipe" / "native-pair-recipe-v1.tsv";
    config.translator = install / "translator" / "thps_p8_translate";
    config.sdk_identity = "sdk-test.1";
    std::string recipe = "vertex_hash\tpixel_hash\tparam_gen\n";
    for (int i = 0; i < 12; ++i) recipe += "00000000000000" + std::string(i < 10 ? "0" : "1") + std::to_string(i % 10) + "\t0000000000000001\t-1\n";
    Write(config.recipe, recipe);
    Write(config.game_data / "FXFILES" / "MaterialLibrary.bin.xen", "synthetic material library\n");
    SetStub(mode, sleep_ms);
  }
  void SetStub(const std::string& mode, int sleep_ms = 0) {
    Write(config.translator, StubScript(mode, sleep_ms));
    ::chmod(config.translator.c_str(), 0755);
  }
  fs::path RanMarker() const { return config.translator.parent_path() / "ran"; }
  ~Fixture() { fs::remove_all(root); }
};

// Runs one preparation to completion on the calling thread's behalf.
thps::PrepareSnapshot RunOnce(NativeTranslationSession& session) {
  session.Evaluate();
  if (!session.BeginReview()) return session.Snapshot();
  if (!session.Confirm()) return session.Snapshot();
  session.Join();
  return session.Snapshot();
}

void TestSha256() {
  Check(nt::Sha256Hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "sha256 empty");
  Check(nt::Sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "sha256 abc");
  nt::Sha256 streaming;
  const std::string chunk(1000, 'a');
  for (int i = 0; i < 1000; ++i) streaming.Update(chunk.data(), chunk.size());
  Check(streaming.HexDigest() == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0",
        "sha256 one million a");
  const std::string long_text(200, 'q');
  nt::Sha256 split;
  split.Update(long_text.data(), 63);
  split.Update(long_text.data() + 63, 137);
  Check(split.HexDigest() == nt::Sha256Hex(long_text), "sha256 split across a block edge");
}

nt::SetKeyInputs SampleInputs() {
  nt::SetKeyInputs in;
  in.recipe_sha256 = std::string(64, 'a');
  in.translator_sha256 = std::string(64, 'b');
  in.game_data_sha256 = std::string(64, 'c');
  in.sdk_identity = "sdk-1";
  return in;
}

void TestKey() {
  const nt::SetKeyInputs base = SampleInputs();
  const std::string key = nt::ComputeSetKey(base);
  Check(nt::IsSetKey(key), "key is 32 lowercase hex");
  Check(key == nt::ComputeSetKey(base), "key is deterministic");
  auto changed = [&](auto edit) {
    nt::SetKeyInputs in = base;
    edit(in);
    return nt::ComputeSetKey(in) != key;
  };
  Check(changed([](auto& in) { in.recipe_sha256[0] = 'd'; }), "recipe changes the key");
  Check(changed([](auto& in) { in.translator_sha256[0] = 'd'; }), "translator changes the key");
  Check(changed([](auto& in) { in.game_data_sha256[0] = 'd'; }), "game data changes the key");
  Check(changed([](auto& in) { in.sdk_identity = "sdk-2"; }), "sdk identity changes the key");
  Check(changed([](auto& in) { in.step_version = "2"; }), "step version changes the key");
}

void TestReceipt() {
  nt::Receipt r;
  r.inputs = SampleInputs();
  r.set_key = nt::ComputeSetKey(r.inputs);
  r.pairs = 10;
  r.files = 40;
  r.bytes = 1234;
  r.unavailable = 2;
  r.manifest_sha256 = std::string(64, 'e');
  const std::string text = nt::RenderReceipt(r);
  nt::Receipt back;
  std::string error;
  Check(nt::ParseReceipt(text, &back, &error), "receipt round trip parses");
  Check(back.set_key == r.set_key && back.pairs == 10 && back.files == 40 && back.bytes == 1234 &&
            back.unavailable == 2 && back.manifest_sha256 == r.manifest_sha256 &&
            back.inputs == r.inputs,
        "receipt round trip keeps every field");
  const auto bad = [&](std::string edited, const char* what) {
    nt::Receipt out;
    std::string why;
    Check(!nt::ParseReceipt(edited, &out, &why), what);
  };
  std::string t = text;
  t.replace(t.find("\"pairs\": 10"), 11, "\"pairs\": 11");
  bad(t, "files not four per pair is invalid");
  t = text;
  t.replace(t.find(std::string(64, 'a')), 1, "f");
  bad(t, "inputs edited so the key no longer matches is invalid");
  bad(text + "junk", "trailing junk is invalid");
  t = text;
  t.replace(t.find("\"unavailable\""), 13, "\"unavailabl3\"");
  bad(t, "an unknown key is invalid");
  bad("{}", "an empty object is invalid");
  bad("", "empty text is invalid");
  t = text;
  t.replace(t.find("\"files\": 40"), 11, "\"files\": 0");
  bad(t, "zero files is invalid");
}

void TestProtocol() {
  using K = thps::ToolLine::Kind;
  Check(thps::ParseToolLine("phase translate").kind == K::Phase, "phase line");
  Check(thps::ParseToolLine("phase translate").phase == "translate", "phase name");
  const auto p = thps::ParseToolLine("progress 12 4466");
  Check(p.kind == K::Progress && p.done == 12 && p.total == 4466, "progress line");
  Check(thps::ParseToolLine("progress 5 4").kind == K::None, "progress past total is ignored");
  Check(thps::ParseToolLine("progress 0 0").kind == K::None, "progress with zero total is ignored");
  Check(thps::ParseToolLine("progress x y").kind == K::None, "garbled progress is ignored");
  const auto ok = thps::ParseToolLine("result ok pairs=4466 files=17864 bytes=421510441 unavailable=2 manifest_sha256=" +
                                      std::string(64, '1'));
  Check(ok.kind == K::ResultOk && ok.pairs == 4466 && ok.files == 17864 && ok.unavailable == 2 &&
            ok.bytes == 421510441 && ok.manifest_sha256 == std::string(64, '1'),
        "result ok line");
  Check(thps::ParseToolLine("result ok pairs=1").kind == K::None, "partial result ok is not a result");
  const auto e = thps::ParseToolLine("result error 4");
  Check(e.kind == K::ResultError && e.error_code == 4, "result error line");
  Check(thps::ParseToolLine("result cancelled").kind == K::ResultCancelled, "result cancelled line");
  Check(thps::ParseToolLine("unavailable 0693ac90:54b895ac").kind == K::Unavailable, "unavailable line");
  Check(thps::ParseToolLine("hello there").kind == K::None, "unknown line");
  Check(thps::FailureForToolExit(2) == PrepareFailure::BadInput, "exit 2 = bad input");
  Check(thps::FailureForToolExit(3) == PrepareFailure::Refused, "exit 3 = refusal");
  Check(thps::FailureForToolExit(4) == PrepareFailure::WriteError, "exit 4 = write error");
  Check(thps::FailureForToolExit(-1) == PrepareFailure::ToolFailed, "no exit code = tool failed");
  Check(thps::FailureForToolExit(139) == PrepareFailure::ToolFailed, "crash = tool failed");

  thps::ProgressEstimator est;
  est.Update(1000, 0, 1000);
  Check(est.EtaSeconds() == -1, "no eta before there is signal");
  est.Update(1100, 10, 1000);
  Check(est.EtaSeconds() == -1, "no eta under 3 percent or 1.5 s");
  est.Update(5000, 500, 1000);
  Check(est.EtaSeconds() == 4, "eta from the observed rate (500 in 4 s -> 4 s left)");
  est.Reset();
  Check(est.EtaSeconds() == -1, "reset forgets");
}

void TestEvaluateAndHappyPath() {
  Fixture f("happy");
  NativeTranslationSession session(f.config);
  const auto& e0 = session.Evaluate();
  Check(e0.status == TranslationStatus::Needed, "fresh install needs preparation");
  Check(nt::IsSetKey(e0.key), "expected key computed");
  Check(thps::EstimateRequiredBytes(f.config.recipe) == 12 * thps::kBytesPerRecipeRow + thps::kSpaceMarginBytes,
        "space estimate counts recipe rows, not the header");

  Check(!session.Confirm(), "Confirm without a review is refused (explicit consent)");
  Check(session.Snapshot().state == PrepareState::Idle, "still idle");
  Check(session.BeginReview(), "review begins");
  Check(session.Snapshot().state == PrepareState::Review && !fs::exists(f.RanMarker()),
        "review runs nothing");
  session.Cancel();
  Check(session.Snapshot().state == PrepareState::Idle, "cancel in review returns to idle");
  Check(!fs::exists(f.RanMarker()) && !fs::exists(f.config.store / nt::kActiveName), "nothing was written");

  const auto done = RunOnce(session);
  Check(done.state == PrepareState::Succeeded, "stub run succeeds");
  Check(done.pairs == 12 && done.fraction == 1.0 && done.tool_exit == 0, "success snapshot");
  const auto& e1 = session.Evaluate();
  Check(e1.status == TranslationStatus::Ready, "after the run the set is Ready");
  Check(e1.active_key == e1.key, "active.json selects the key");
  Check(fs::is_regular_file(e1.set_dir / nt::kReceiptName) && fs::is_regular_file(e1.set_dir / nt::kManifestName),
        "receipt and manifest are in the set");
  Check(nt::CountSetFiles(e1.set_dir) == 48, "48 translated files");
  Check(!fs::exists(f.config.store / (e1.key + ".partial")), "no work directory remains");
  Check(!fs::exists(f.config.store / (e1.key + ".manifest.tmp")), "no manifest temp remains");
  Check(nt::VerifySetFull(e1.set_dir, e1.key).ok(), "full verification passes");

  // A later launch reopens it: still Ready, and the tool is not run again.
  fs::remove(f.RanMarker());
  NativeTranslationSession later(f.config);
  Check(later.Evaluate().status == TranslationStatus::Ready, "a later launch finds it Ready");
  Check(!fs::exists(f.RanMarker()), "...without running the tool");
}

void TestWorkersAndAdoption() {
  Fixture f("workers");
  f.config.workers = 8;
  {
    NativeTranslationSession session(f.config);
    Check(RunOnce(session).state == PrepareState::Succeeded, "run with workers succeeds");
    Check(Slurp(f.config.translator.parent_path() / "workers") == "8\n", "the tool is told --workers 8");
  }
  Fixture g("noworkers");
  {
    NativeTranslationSession session(g.config);
    Check(RunOnce(session).state == PrepareState::Succeeded, "run without workers succeeds");
    Check(!fs::exists(g.config.translator.parent_path() / "workers"), "0 leaves the tool's own default");
  }

  // Per-device: a set an earlier build wrote inside a profile is adopted once.
  const fs::path legacy = f.root / "profiles" / "default" / nt::kStoreDirName;
  const fs::path shared = f.root / "shared" / nt::kStoreDirName;
  fs::create_directories(legacy.parent_path());
  fs::rename(f.config.store, legacy);
  Check(thps::AdoptLegacyTranslationStore(legacy, shared), "a profile-local store moves to the shared place");
  Check(!fs::exists(legacy) && fs::is_regular_file(shared / nt::kActiveName), "moved, not copied");
  f.config.store = shared;
  NativeTranslationSession adopted(f.config);
  Check(adopted.Evaluate().status == TranslationStatus::Ready, "the adopted set is Ready without work");
  // A second profile with its own old store never overwrites the shared one.
  const fs::path other = f.root / "profiles" / "deck" / nt::kStoreDirName;
  Write(other / nt::kActiveName, "{}");
  Check(!thps::AdoptLegacyTranslationStore(other, shared) && fs::exists(other / nt::kActiveName),
        "an existing shared store wins; the other profile's copy is left alone");
  Check(!thps::AdoptLegacyTranslationStore(f.root / "nothing", f.root / "elsewhere"), "nothing to adopt");
}

void TestUnavailable() {
  Fixture f("unavail");
  fs::remove(f.config.recipe);
  NativeTranslationSession a(f.config);
  Check(a.Evaluate().status == TranslationStatus::Unavailable && a.evaluation().reason == thps::UnavailableReason::NoRecipe,
        "no recipe");
  Write(f.config.recipe, "vertex_hash\tpixel_hash\tparam_gen\n0000000000000001\t0000000000000002\t-1\n");
  fs::remove(f.config.translator);
  Check(a.Evaluate().reason == thps::UnavailableReason::NoTranslator, "no translator");
  f.SetStub("ok");
  fs::remove(f.config.game_data / "FXFILES" / "MaterialLibrary.bin.xen");
  Check(a.Evaluate().reason == thps::UnavailableReason::NoGameData, "no game data");
  a.BeginReview();
  a.Confirm();
  a.Join();
  Check(a.Snapshot().failure == PrepareFailure::Unavailable, "running while unavailable fails cleanly");
}

void TestStaleKeysAndCleanup() {
  Fixture f("stale");
  NativeTranslationSession session(f.config);
  Check(RunOnce(session).state == PrepareState::Succeeded, "first set");
  const std::string first_key = session.evaluation().key;
  const std::string recipe_v1 = Slurp(f.config.recipe);

  // The shipped recipe changes (an update): the key moves, the old set is stale.
  Write(f.config.recipe, recipe_v1 + "00000000000000aa\t0000000000000002\t-1\n");
  const auto& e = session.Evaluate();
  Check(e.status == TranslationStatus::Stale, "changed recipe makes the selected set Stale");
  Check(e.key != first_key && e.active_key == first_key, "keys differ");
  Check(RunOnce(session).state == PrepareState::Succeeded, "second set");
  const std::string second_key = session.evaluation().key;
  Check(session.Evaluate().status == TranslationStatus::Ready && session.evaluation().set_ready &&
            session.evaluation().set_dir == nt::SetDirectory(f.config.store, second_key),
        "the new set is Ready, found by its key");
  Check(nt::ReadActiveKey(f.config.store) == first_key,
        "the older version's valid selection is left in active.json (side by side)");
  Check(fs::is_directory(nt::SetDirectory(f.config.store, first_key)), "the old set is left in place");

  // Side by side: the older version (the first recipe) runs again. Its set is still
  // there, so it is Ready at once: nothing is re-prepared, nothing re-selected.
  fs::remove(f.RanMarker());
  Write(f.config.recipe, recipe_v1);
  NativeTranslationSession older(f.config);
  Check(older.Evaluate().status == TranslationStatus::Ready && older.evaluation().key == first_key,
        "switching back to the older version finds its own set Ready");
  Write(f.config.recipe, recipe_v1 + "00000000000000aa\t0000000000000002\t-1\n");
  Check(session.Evaluate().status == TranslationStatus::Ready && session.evaluation().key == second_key,
        "and switching forward again finds the newer set Ready");
  Check(!fs::exists(f.RanMarker()), "...with no tool run either way");

  const auto stale = thps::ListStaleSets(f.config.store, second_key);
  Check(stale.size() == 1 && stale[0] == first_key, "only the old key is listed as stale");
  Check(thps::RemoveStaleSets(f.config.store, second_key) == 1, "cleanup removes it");
  Check(!fs::exists(nt::SetDirectory(f.config.store, first_key)) && fs::is_directory(nt::SetDirectory(f.config.store, second_key)),
        "cleanup keeps the active set");
  // The selector now names a removed set: the next publish replaces it.
  Check(session.Evaluate().status == TranslationStatus::Ready, "the kept set is still Ready");

  // Translator or game-data changes move the key too.
  f.SetStub("ok", 0);
  Write(f.config.translator, Slurp(f.config.translator) + "# new build\n");
  ::chmod(f.config.translator.c_str(), 0755);
  Check(session.Evaluate().status != TranslationStatus::Ready, "a new translator build needs its own set");
  Check(RunOnce(session).state == PrepareState::Succeeded, "third set");
  Check(nt::ReadActiveKey(f.config.store) == session.evaluation().key,
        "a selector naming no valid set is replaced by the new one");
  Check(session.Evaluate().status == TranslationStatus::Ready, "third set Ready");
  Write(f.config.game_data / "FXFILES" / "MaterialLibrary.bin.xen", "different disc\n");
  Check(session.Evaluate().status == TranslationStatus::Stale, "different game data is Stale");
}

void TestTamper() {
  Fixture f("tamper");
  NativeTranslationSession session(f.config);
  RunOnce(session);
  const fs::path dir = session.evaluation().set_dir;
  const std::string key = session.evaluation().key;

  const std::string receipt = Slurp(dir / nt::kReceiptName);
  Write(dir / nt::kReceiptName, receipt + " ");  // junk after the closing brace
  Check(session.Evaluate().status == TranslationStatus::Ready, "trailing whitespace is harmless");
  std::string edited = receipt;
  edited.replace(edited.find("\"pairs\": 12"), 11, "\"pairs\": 13");
  Write(dir / nt::kReceiptName, edited);
  Check(session.Evaluate().status == TranslationStatus::Damaged, "an edited receipt is Damaged");
  Check(nt::CheckSetCheap(dir, key).check == nt::SetCheck::InvalidReceipt, "...as an invalid receipt");
  Write(dir / nt::kReceiptName, "not json");
  Check(nt::CheckSetCheap(dir, key).check == nt::SetCheck::InvalidReceipt, "garbage receipt");
  fs::remove(dir / nt::kReceiptName);
  Check(nt::CheckSetCheap(dir, key).check == nt::SetCheck::MissingReceipt, "no receipt");
  Check(session.Evaluate().status == TranslationStatus::Damaged, "missing receipt on the selected set is Damaged");

  // Preparing again replaces the damaged set of the same key.
  Check(RunOnce(session).state == PrepareState::Succeeded, "repair run");
  Check(session.Evaluate().status == TranslationStatus::Ready, "repaired");

  // A file removed: cheap count check catches it; a flipped byte only the full one.
  const fs::path victim = dir / "translated_0000000000000000_0000000000000000.json";
  const std::string original = Slurp(victim);
  Write(victim, original + "x");
  Check(nt::CheckSetCheap(dir, key).ok(), "the cheap check does not read file bytes");
  Check(nt::VerifySetFull(dir, key).check == nt::SetCheck::HashMismatch, "the full check catches a changed file");
  Write(victim, original);
  Check(nt::VerifySetFull(dir, key).ok(), "restored file verifies");
  fs::remove(victim);
  Check(nt::CheckSetCheap(dir, key).check == nt::SetCheck::CountMismatch, "a removed file changes the count");
  Check(session.Evaluate().status == TranslationStatus::Damaged, "...and the set is Damaged");
  Write(victim, original);
  const fs::path miss_pair = dir / "translated_1111111111111111_2222222222222222.json";
  Write(miss_pair, "{}");
  Check(nt::CheckSetCheap(dir, key).ok(), "a pair the in-game miss path added keeps the set valid");
  Check(nt::VerifySetFull(dir, key).ok(), "...and the full check still verifies the receipt's own files");
  Check(session.Evaluate().status == TranslationStatus::Ready, "...and the launcher does not ask to prepare again");
  fs::remove(miss_pair);
  std::string manifest = Slurp(dir / nt::kManifestName);
  manifest[0] = manifest[0] == 't' ? 'u' : 't';
  Write(dir / nt::kManifestName, manifest);
  Check(nt::VerifySetFull(dir, key).check == nt::SetCheck::ManifestMismatch, "a tampered manifest is caught");
  Check(nt::CheckSetCheap(dir, std::string(32, '0')).check == nt::SetCheck::KeyMismatch, "wrong expected key");
}

void TestFailures() {
  struct Case {
    const char* mode;
    PrepareFailure failure;
    int exit_code;
  };
  const Case cases[] = {
      {"exit2", PrepareFailure::BadInput, 2},   {"exit3", PrepareFailure::Refused, 3},
      {"exit4", PrepareFailure::WriteError, 4}, {"sigkill", PrepareFailure::ToolFailed, -1},
      {"nores", PrepareFailure::ToolFailed, 0}, {"badmanifest", PrepareFailure::ToolFailed, 0},
  };
  for (const Case& c : cases) {
    Fixture f(std::string("fail-") + c.mode, c.mode);
    NativeTranslationSession session(f.config);
    const auto snap = RunOnce(session);
    const std::string what = std::string(c.mode) + ": ";
    Check(snap.state == PrepareState::Failed, (what + "run fails").c_str());
    Check(snap.failure == c.failure, (what + "maps to the right failure").c_str());
    Check(snap.tool_exit == c.exit_code, (what + "exit code recorded").c_str());
    Check(!fs::exists(f.config.store / nt::kActiveName), (what + "nothing is selected").c_str());
    bool leftovers = false;
    for (const auto& entry : fs::directory_iterator(f.config.store)) {
      const std::string name = entry.path().filename().string();
      if (name != nt::kLockName) leftovers = true;
    }
    Check(!leftovers, (what + "no set, work directory or manifest remains").c_str());
    Check(session.Evaluate().status == TranslationStatus::Needed, (what + "still Needed").c_str());
    // And the next try, with a good tool, works (nothing was poisoned).
    f.SetStub("ok");
    Check(RunOnce(session).state == PrepareState::Succeeded, (what + "a retry succeeds").c_str());
  }
}

void TestResumeAfterKill() {
  Fixture f("resume", "sigkill");
  NativeTranslationSession session(f.config);
  RunOnce(session);
  // SIGKILL leaves the work directory behind (the tool never got to clean up);
  // the session removed it at the end of the failed run, but simulate a dead
  // launcher too: a stale partial plus a stale manifest temp.
  const std::string key = session.evaluation().key;
  Write(f.config.store / (key + ".partial") / "translated_dead_dead.abi", "half");
  Write(f.config.store / (key + ".manifest.tmp"), "half");
  f.SetStub("ok");
  const auto snap = RunOnce(session);  // (the new stub is a new translator build, so a new key)
  const std::string fresh = session.evaluation().key;
  Check(snap.state == PrepareState::Succeeded, "a run after a kill starts clean and succeeds");
  Check(!fs::exists(f.config.store / (key + ".partial")) && !fs::exists(f.config.store / (key + ".manifest.tmp")),
        "stale work of the dead run is gone");
  Check(nt::CountSetFiles(nt::SetDirectory(f.config.store, fresh)) == 48, "the set holds only this run's files");
  // Same key this time: a dead run's partial for the SAME key must not leak in.
  fs::remove_all(nt::SetDirectory(f.config.store, fresh));
  fs::remove(f.config.store / nt::kActiveName);
  Write(f.config.store / (fresh + ".partial") / "translated_dead_dead.abi", "half");
  const auto again = RunOnce(session);
  Check(again.state == PrepareState::Succeeded, "same-key run after a dead partial succeeds");
  Check(!fs::exists(nt::SetDirectory(f.config.store, fresh) / "translated_dead_dead.abi") &&
            nt::CountSetFiles(nt::SetDirectory(f.config.store, fresh)) == 48,
        "no leftover from the dead run");
}

void TestAdoptAfterCrashBeforePublish() {
  Fixture f("adopt");
  NativeTranslationSession session(f.config);
  RunOnce(session);
  fs::remove(f.config.store / nt::kActiveName);  // died between rename and publish
  Check(session.Evaluate().status == TranslationStatus::Ready,
        "a valid set is found by its key, selected or not (its receipt is written last)");
  fs::remove(f.RanMarker());
  const auto snap = RunOnce(session);
  Check(snap.state == PrepareState::Succeeded && snap.adopted, "the existing valid set is adopted");
  Check(!fs::exists(f.RanMarker()), "...without running the tool");
  Check(session.Evaluate().status == TranslationStatus::Ready &&
            nt::ReadActiveKey(f.config.store) == session.evaluation().key,
        "and selected, since nothing valid was");
}

void TestCancel() {
  Fixture f("cancel", "ok", 20);
  NativeTranslationSession session(f.config);
  session.Evaluate();
  session.BeginReview();
  session.Confirm();
  for (int i = 0; i < 200; ++i) {
    if (session.Snapshot().done >= 2) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  Check(session.Snapshot().state == PrepareState::Running && session.Snapshot().done >= 2, "run is in progress");
  Check(session.Snapshot().fraction > 0.08 && session.Snapshot().fraction < 1.0, "fraction is partway");
  session.Cancel();
  session.Join();
  const auto snap = session.Snapshot();
  Check(snap.state == PrepareState::Cancelled, "cancel ends Cancelled");
  Check(!fs::exists(f.config.store / nt::kActiveName), "nothing selected");
  bool leftovers = false;
  for (const auto& entry : fs::directory_iterator(f.config.store))
    if (entry.path().filename() != nt::kLockName) leftovers = true;
  Check(!leftovers, "the tool's own cleanup (and ours) left nothing");
  session.Acknowledge();
  Check(session.Snapshot().state == PrepareState::Idle, "acknowledge returns to idle");
}

void TestNoSpace() {
  Fixture f("nospace");
  f.config.free_space = [](const fs::path&) { return std::uint64_t{10} * 1024 * 1024; };
  NativeTranslationSession session(f.config);
  const auto snap = RunOnce(session);
  Check(snap.state == PrepareState::Failed && snap.failure == PrepareFailure::NoSpace, "too little room refuses");
  Check(snap.free_bytes == 10u * 1024 * 1024 && snap.needed_bytes > snap.free_bytes, "the numbers are reported");
  Check(!fs::exists(f.RanMarker()), "the tool never ran");
  f.config.free_space = [](const fs::path&) { return std::uint64_t{0}; };  // unknown: do not refuse
  NativeTranslationSession unknown(f.config);
  Check(RunOnce(unknown).state == PrepareState::Succeeded, "unknown free space does not block");
}

// A disk that fills during the run (the up-front check passed): a write failure
// or a tool that stopped without a result is "not enough disk space" in the
// store's folder, never a tool failure.
void TestDiskFullMidRun() {
  for (const char* mode : {"exit4", "nores", "sigkill"}) {
    Fixture f(std::string("diskfull-") + mode, mode);
    auto calls = std::make_shared<int>(0);
    f.config.free_space = [calls](const fs::path&) {
      return ++*calls == 1 ? std::uint64_t{50} * 1000 * 1000 * 1000 : std::uint64_t{4} * 1000 * 1000;
    };
    NativeTranslationSession session(f.config);
    const auto snap = RunOnce(session);
    const std::string what = std::string("disk full mid-run (") + mode + "): ";
    Check(snap.state == PrepareState::Failed && snap.failure == PrepareFailure::NoSpace,
          (what + "reported as no space").c_str());
    Check(snap.space_folder == f.config.store, (what + "names the store folder").c_str());
    Check(snap.free_bytes == 4'000'000 && snap.needed_bytes > snap.free_bytes,
          (what + "the numbers are the ones after the failure").c_str());
    Check(fs::exists(f.RanMarker()), (what + "the tool ran").c_str());
    Check(!fs::exists(f.config.store / nt::kActiveName), (what + "nothing is selected").c_str());
  }
  // With room left, a write failure stays a write failure, and names the folder.
  Fixture f("diskfull-room", "exit4");
  f.config.free_space = [](const fs::path&) { return std::uint64_t{50} * 1000 * 1000 * 1000; };
  NativeTranslationSession session(f.config);
  const auto snap = RunOnce(session);
  Check(snap.failure == PrepareFailure::WriteError && snap.space_folder == f.config.store,
        "a write failure with room left is a write error in the store folder");
}

// A real full disk: the store sits on a 2 MB tmpfs (tests/disk_full_tmpfs.sh
// mounts it in a private mount namespace). The up-front check is told there is
// room, so the tool's own write hits ENOSPC; what the player reads is decided by
// the free space the session measures for real afterwards.
void TestRealDiskFull(const char* root) {
  Fixture f("real-diskfull", "fill");
  f.config.store = fs::path(root) / nt::kStoreDirName;
  auto calls = std::make_shared<int>(0);
  f.config.free_space = [calls](const fs::path& p) {
    return ++*calls == 1 ? std::uint64_t{50} * 1000 * 1000 * 1000 : thps::platform::FreeSpaceBytes(p);
  };
  // Fill the tmpfs to under the step's need first, as a nearly full disk is.
  {
    std::ofstream ballast(fs::path(root) / "ballast", std::ios::binary);
    const std::string block(64 * 1024, '\0');
    for (int i = 0; i < 16; ++i) ballast << block;  // 1 MB of 2
  }
  NativeTranslationSession session(f.config);
  const auto snap = RunOnce(session);
  Check(snap.state == PrepareState::Failed, "real ENOSPC: the run fails");
  Check(snap.tool_exit == 4, "real ENOSPC: the tool's write failed (exit 4)");
  Check(snap.failure == PrepareFailure::NoSpace, "real ENOSPC: reported as not enough disk space");
  Check(snap.space_folder == f.config.store, "real ENOSPC: the store folder is named");
  Check(snap.free_bytes > 0 && snap.free_bytes < snap.needed_bytes, "real ENOSPC: measured free space reported");
  std::error_code ec;
  fs::remove(fs::path(root) / "ballast", ec);
}

// The space check counts the pipeline cook on an install that cooks.
void TestNoSpaceCountsTheCook() {
  Fixture f("nospace-cook");
  Write(f.install / "recipe" / "native-pipeline-recipe-v1.tsv",
        "# comment\n# comment\n1\tkey-a\n1\tkey-b\n0\tkey-c\n");
  Write(f.install / "translator" / "thps_p8_pipeline_cook", "#!/bin/sh\nexit 6\n");
  ::chmod((f.install / "translator" / "thps_p8_pipeline_cook").c_str(), 0755);
  f.config.cook = thps::pipeline_cook::DescribeCookInstall(f.install);
  f.config.pipelines_store = f.root / "user" / thps::pipeline_cook::kStoreDirName;
  Check(thps::EstimateCookBytes(f.config.cook) == 3 * thps::kBytesPerPipelineRow + thps::kCookMarginBytes,
        "cook estimate: data rows at 48 KB plus the margin");
  Check(thps::EstimatePrepareBytes(f.config) ==
            thps::EstimateRequiredBytes(f.config.recipe) + thps::EstimateCookBytes(f.config.cook),
        "the prepare estimate is the set plus the cook");
  // Room for the set alone, not for the set and the cook.
  const std::uint64_t room = thps::EstimateRequiredBytes(f.config.recipe) + 1000;
  f.config.free_space = [room](const fs::path&) { return room; };
  NativeTranslationSession session(f.config);
  const auto snap = RunOnce(session);
  Check(snap.state == PrepareState::Failed && snap.failure == PrepareFailure::NoSpace &&
            snap.needed_bytes == thps::EstimatePrepareBytes(f.config) && snap.space_folder == f.config.store,
        "the up-front check needs room for the set and the cook");
  Check(!fs::exists(f.RanMarker()), "the tool never ran");
}

void TestSecondInstance() {
  Fixture f("second", "ok", 20);
  NativeTranslationSession first(f.config);
  first.Evaluate();
  first.BeginReview();
  first.Confirm();
  for (int i = 0; i < 200 && first.Snapshot().done < 1; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  NativeTranslationSession second(f.config);
  const auto snap = RunOnce(second);
  Check(snap.state == PrepareState::Failed && snap.failure == PrepareFailure::Busy, "a second instance is refused");
  first.Join();
  Check(first.Snapshot().state == PrepareState::Succeeded, "the first run is unaffected");
  NativeTranslationSession third(f.config);
  Check(third.Evaluate().status == TranslationStatus::Ready, "and its set is valid");
}

void TestCasConflict() {
  Fixture f("cas");
  const std::string other(32, '7');
  f.config.hook = [&](std::string_view stage) {
    if (stage == "before_publish")
      Write(f.config.store / nt::kActiveName, nt::RenderActive(other));  // someone else published
  };
  NativeTranslationSession session(f.config);
  const auto snap = RunOnce(session);
  Check(snap.state == PrepareState::Failed && snap.failure == PrepareFailure::PublishConflict,
        "a changed active.json refuses the publish");
  Check(nt::ReadActiveKey(f.config.store) == other, "the other selection is untouched");
}

void TestActiveSelector() {
  Fixture f("active");
  fs::create_directories(f.config.store);
  Check(nt::ReadActiveKey(f.config.store).empty(), "no selector yet");
  Check(!nt::WriteActiveAtomic(f.config.store, "not-a-key", nullptr), "a bad key is refused");
  const std::string key(32, 'a');
  Check(nt::WriteActiveAtomic(f.config.store, key, nullptr), "write");
  Check(nt::ReadActiveKey(f.config.store) == key, "read back");
  Check(!fs::exists(f.config.store / "active.json.tmp"), "no temp left");
  Write(f.config.store / nt::kActiveName, "{\n \"schema\": \"x\",\n \"set_key\": \"" + key + "\"\n}\n");
  Check(nt::ReadActiveKey(f.config.store).empty(), "wrong schema selects nothing");
  Write(f.config.store / nt::kActiveName, "garbage");
  Check(nt::ReadActiveKey(f.config.store).empty(), "garbage selects nothing");
}

void TestPreflight() {
  Fixture f("preflight");
  const fs::path user = f.root / "user";
  NativeTranslationSession session(f.config);
  RunOnce(session);
  const std::string key = session.evaluation().key;
  const std::string rel = std::string(nt::kStoreDirName) + "/" + key;

  auto r = nt::PreflightTranslationDir(rel, user);
  Check(r.ok && r.set_dir == (user / nt::kStoreDirName / key), "relative dir resolves under the user data root and passes");
  r = nt::PreflightTranslationDir((user / nt::kStoreDirName / key).string(), {});
  Check(r.ok, "absolute dir passes with no user data root");
  r = nt::PreflightTranslationDir("@TRANSLATIONS@", user);
  Check(r.ok && r.set_dir == (user / nt::kStoreDirName / key), "the placeholder resolves through active.json");
  r = nt::PreflightTranslationDir("@TRANSLATIONS@", {});
  Check(!r.ok && !r.message.empty(), "the placeholder with no user data root is refused with a sentence");
  r = nt::PreflightTranslationDir(rel, {});
  Check(!r.ok, "a relative dir with no user data root is refused");
  r = nt::PreflightTranslationDir(std::string(nt::kStoreDirName) + "/" + std::string(32, '0'), user);
  Check(!r.ok && r.message.find("not been prepared") != std::string::npos, "a missing set says it was not prepared");

  const fs::path dir = user / nt::kStoreDirName / key;
  fs::remove(dir / "translated_0000000000000000_0000000000000000.abi");
  r = nt::PreflightTranslationDir(rel, user);
  Check(!r.ok && r.message.find("incomplete") != std::string::npos, "a missing file is refused as incomplete");
  Write(dir / "translated_0000000000000000_0000000000000000.abi", "x0abi");
  Check(nt::PreflightTranslationDir(rel, user).ok, "restored");
  fs::remove(dir / nt::kReceiptName);
  Check(!nt::PreflightTranslationDir(rel, user).ok, "no receipt is refused");
  fs::remove(user / nt::kStoreDirName / nt::kActiveName);
  Check(!nt::PreflightTranslationDir("@TRANSLATIONS@", user).ok, "no active.json is refused");
}

// Update-path gap U1: a set that is self-consistent but made for another recipe,
// translator, game data or SDK build is refused (stale), a matching one passes.
void TestPreflightComparesTheInstall() {
  Fixture f("preflight-install");
  const fs::path user = f.root / "user";
  NativeTranslationSession session(f.config);
  RunOnce(session);
  const std::string rel = std::string(nt::kStoreDirName) + "/" + session.evaluation().key;
  const fs::path material = f.config.game_data / "FXFILES" / "MaterialLibrary.bin.xen";
  nt::PreflightInstall install{f.config.recipe, f.config.translator, material, f.config.sdk_identity};

  auto r = nt::PreflightTranslationDir(rel, user, &install);
  Check(r.ok && !r.stale, "a set matching the install is accepted");
  r = nt::PreflightTranslationDir("@TRANSLATIONS@", user, &install);
  Check(r.ok, "the placeholder form is accepted too");

  const std::string recipe = Slurp(f.config.recipe);
  Write(f.config.recipe, recipe + "00000000000000ff\t0000000000000001\t-1\n");
  r = nt::PreflightTranslationDir(rel, user, &install);
  Check(!r.ok && r.stale && r.message.find("no longer matches") != std::string::npos,
        "a changed recipe is refused as stale");
  Write(f.config.recipe, recipe);
  Check(nt::PreflightTranslationDir(rel, user, &install).ok, "restoring the recipe restores acceptance");

  const std::string tool = Slurp(f.config.translator);
  f.SetStub("exit4");
  r = nt::PreflightTranslationDir(rel, user, &install);
  Check(!r.ok && r.stale, "a different translator is refused as stale");
  Write(f.config.translator, tool);
  ::chmod(f.config.translator.c_str(), 0755);
  Check(nt::PreflightTranslationDir(rel, user, &install).ok, "restoring the translator restores acceptance");

  Write(material, "another disc\n");
  Check(nt::PreflightTranslationDir(rel, user, &install).stale, "different game data is stale");
  Write(material, "synthetic material library\n");

  install.sdk_identity = "sdk-test.2";
  Check(nt::PreflightTranslationDir(rel, user, &install).stale, "a different SDK build is stale");
  install.sdk_identity = f.config.sdk_identity;

  fs::remove(f.config.recipe);
  fs::remove(f.config.translator);
  Check(nt::PreflightTranslationDir(rel, user, &install).ok,
        "an input the install does not ship is not compared");
  Check(nt::PreflightTranslationDir(rel, user).ok, "no install context keeps the old check");
}

void TestLockIsPerStoreAndReleased() {
  Fixture f("lock");
  nt::StoreLock a, b;
  bool busy = false;
  std::string error;
  Check(nt::StoreLock::Acquire(f.config.store, &a, &busy, &error) && a.held(), "first acquire");
  Check(!nt::StoreLock::Acquire(f.config.store, &b, &busy, &error) && busy, "second is busy");
  a.Release();
  Check(nt::StoreLock::Acquire(f.config.store, &b, &busy, &error) && b.held(), "free after release");
}


// Shader cooking: the cook key, the receipt and the cheap check.
void TestPipelineCook() {
  namespace pc = thps::pipeline_cook;
  pc::CookKeyInputs in;
  in.set_key = std::string(32, 'a');
  in.recipe_sha256 = std::string(64, 'b');
  in.tool_sha256 = std::string(64, 'c');
  in.device.vendor_id = 0x1002;
  in.device.device_id = 0x163f;
  in.device.driver_version = 104865795;
  in.device.cache_uuid = std::string(32, 'd');
  in.device.name = "AMD Custom GPU 0405 (RADV VANGOGH)";
  const std::string key = pc::ComputeCookKey(in);
  Check(nt::IsSetKey(key), "cook key is 32 lowercase hex");
  const auto changed = [&](auto edit) {
    pc::CookKeyInputs other = in;
    edit(other);
    return pc::ComputeCookKey(other) != key;
  };
  Check(changed([](auto& o) { o.set_key[0] = 'b'; }), "the set changes the cook key");
  Check(changed([](auto& o) { o.recipe_sha256[0] = 'a'; }), "the recipe changes the cook key");
  Check(changed([](auto& o) { o.tool_sha256[0] = 'a'; }), "the cook tool changes the cook key");
  Check(changed([](auto& o) { o.device.driver_version++; }), "a driver update changes the cook key");
  Check(changed([](auto& o) { o.device.cache_uuid[0] = 'e'; }), "the cache uuid changes the cook key");
  Check(changed([](auto& o) { o.device.device_id++; }), "another GPU changes the cook key");
  Check(!changed([](auto& o) { o.device.name = "renamed"; }), "the device name is not part of the key");

  pc::DeviceIdentity parsed;
  Check(pc::ParseIdentityText(pc::IdentityText(in.device), &parsed) && parsed.same_device(in.device),
        "identity text round-trips");
  Check(!pc::ParseIdentityText("vendor=1002 device=163f driver=1", &parsed), "identity without uuid refused");

  pc::CookReceipt r;
  r.cook_key = key;
  r.inputs = in;
  r.pipelines = 597;
  r.created = 590;
  r.failed = 7;
  r.unresolved = 3;
  r.cache_bytes = 12345;
  r.cook_ms = 9000;
  pc::CookReceipt back;
  std::string why;
  Check(pc::ParseCookReceipt(pc::RenderCookReceipt(r), &back, &why) && back.cook_key == key &&
            back.created == 590 && back.inputs.device.same_device(in.device),
        "cook receipt round-trips");
  pc::CookReceipt bad = r;
  bad.inputs.device.driver_version++;
  Check(!pc::ParseCookReceipt(pc::RenderCookReceipt(bad), nullptr, nullptr), "a receipt whose key is not its inputs' hash is refused");

  const fs::path store = fs::temp_directory_path() / ("thp8-cook-test-" + std::to_string(::getpid()));
  std::error_code ec;
  fs::remove_all(store, ec);
  const fs::path dir = store / key;
  fs::create_directories(dir);
  Check(pc::CheckCookCheap(dir, key) == pc::CookCheck::Missing, "no receipt: missing");
  { std::ofstream(dir / pc::kReceiptName) << pc::RenderCookReceipt(r); }
  Check(pc::CheckCookCheap(dir, key) == pc::CookCheck::FilesMissing, "receipt without files: incomplete");
  { std::ofstream(dir / pc::kPrewarmName) << "x"; std::ofstream(dir / pc::kVkCacheName) << "y"; }
  Check(pc::CheckCookCheap(dir, key) == pc::CookCheck::Ok, "receipt and files: ok");
  Check(pc::CheckCookCheap(dir, std::string(32, 'f')) == pc::CookCheck::KeyMismatch, "another expected key: mismatch");
  pc::CookInstall none;
  Check(!none.required(), "an install without recipe and tool needs no cook");
  fs::remove_all(store, ec);
}
}  // namespace

int main() {
  if (const char* tmpfs = std::getenv("THPS_P8_DISK_FULL_ROOT")) {
    // tests/disk_full_tmpfs.sh: only the real ENOSPC case, on a 2 MB tmpfs.
    TestRealDiskFull(tmpfs);
    if (g_failures) {
      std::cerr << g_failures << " check(s) failed\n";
      return 1;
    }
    std::cout << "native_translation_session (real disk full): ok\n";
    return 0;
  }
  TestSha256();
  TestKey();
  TestReceipt();
  TestPipelineCook();
  TestProtocol();
  TestEvaluateAndHappyPath();
  TestWorkersAndAdoption();
  TestUnavailable();
  TestStaleKeysAndCleanup();
  TestTamper();
  TestFailures();
  TestResumeAfterKill();
  TestAdoptAfterCrashBeforePublish();
  TestCancel();
  TestNoSpace();
  TestDiskFullMidRun();
  TestNoSpaceCountsTheCook();
  TestSecondInstance();
  TestCasConflict();
  TestActiveSelector();
  TestPreflight();
  TestPreflightComparesTheInstall();
  TestLockIsPerStoreAndReleased();
  if (g_failures) {
    std::cerr << g_failures << " check(s) failed\n";
    return 1;
  }
  std::cout << "native_translation_session: ok\n";
  return 0;
}
