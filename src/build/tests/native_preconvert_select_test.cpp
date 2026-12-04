// native_texture_preconvert_own_samples (preconvert_select.h): a list's samples and its qualification do not move when other lists are added,
// and the level-specific list wins over lists of shared textures. Synthetic levels shaped like the Deck's (dp568-1, 2026-11-07): a list's
// pre-entry items are the common set (loading screen, skater, HUD), the level's early textures and a few stale ones of the level recorded before
// it; its later items are the level's streamed textures. In the gap before a level only the common set, its early textures and the session's
// previous level's stale ones are loaded - so samples over all items (mode 1) cannot reach 0.85 (the Deck: 0.81 at cretepark), samples over the
// pre-entry items (mode 2) can. Lists are added one by one with growing overlap (an entry that recorded another level's textures beside its own,
// the drift seen on player534h); after every addition the coming level's list must still score >= 0.85 under mode 2 and be chosen.
#include "preconvert_select.h"
#include <algorithm>
#include <cstdio>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace thps::preconvert_select;

namespace {
unsigned failures = 0, checks = 0;
void check(bool ok, const char* what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::fprintf(stderr, "FAIL: %s\n", what);
  }
}
std::uint64_t tex(int level, int k) { return (std::uint64_t(level + 1) << 32) | std::uint64_t(k); }
std::uint64_t common(int k) { return (std::uint64_t(0xC0) << 32) | std::uint64_t(k); }
std::uint64_t loading(int k) { return (std::uint64_t(0xB0) << 32) | std::uint64_t(k); }   // the load screen's own: resident only in gaps
}  // namespace

int main() {
  const int kLevels = 6, kOwn = 1500, kCommon = 200;
  // A list: its items in recording order (pre-entry items first: the common set and a few of the previous level's, then the level's own).
  const int kEarly = 120;   // a level's textures loaded (and converted) before its entry
  const auto make_list = [&](int level, int previous, int own_from, int own_to) {
    std::vector<Item> items;
    for (int k = 0; k < kCommon; ++k) items.push_back({common(k), true, true});
    for (int k = 0; k < 60; ++k) items.push_back({loading(k), true, true});
    for (int k = 0; k < 20; ++k) items.push_back({tex(previous, k), true, true});
    for (int k = 0; k < kEarly; ++k) items.push_back({tex(level, k), true, true});
    for (int k = std::max(own_from, kEarly); k < own_to; ++k) items.push_back({tex(level, k), true, false});
    return items;
  };
  std::vector<std::vector<Item>> lists;
  std::vector<int> label;   // the level whose entry recorded the list (its pre-entry early textures are that level's)
  for (int l = 0; l < kLevels; ++l) {lists.push_back(make_list(l, (l + kLevels - 1) % kLevels, 0, kOwn));label.push_back(l);}
  // In the gap before `level`: its own textures and the common set are loaded; the previous level of THIS session is `came_from`.
  const auto resident_for = [&](int level, int came_from) {
    return [=](std::uint64_t h) {
      const int owner = int(h >> 32) - 1;
      const int k = int(h & 0xffffffffu);
      return (owner == level && k < kEarly) || (h >> 32) == 0xC0 || (h >> 32) == 0xB0 || (owner == came_from && k < 400);
    };
  };
  // What note_here finds 1 s after the entry into `level` (every listed texture of that level - all its lists - and the common set), plus what
  // the gap's first poll adds (the load screen's own textures, loaded before the coming level's data).
  const auto here_for = [&](int level) {
    std::unordered_set<std::uint64_t> h;
    for (const auto& l : lists)
      for (const auto& m : l)
        if (int(m.hash >> 32) - 1 == level || (m.hash >> 32) == 0xC0 || (m.hash >> 32) == 0xB0) h.insert(m.hash);
    return h;
  };
  const auto score = [&](const std::vector<Item>& items, const std::vector<std::size_t>& sm, const std::function<bool(std::uint64_t)>& resident,
                         std::vector<std::uint64_t>* matched) {
    std::size_t n = 0;
    for (const auto k : sm)
      if (resident(items[k].hash)) {
        ++n;
        if (matched) matched->push_back(items[k].hash);
      }
    return sm.empty() ? 0.0 : double(n) / double(sm.size());
  };
  const auto pick = [&](int level, int came_from, bool pre_first, double* chosen_score, double* wrong_max = nullptr) {
    const auto resident = resident_for(level, came_from);
    std::unordered_map<std::uint64_t, std::uint32_t> owners;
    for (const auto& l : lists) {
      std::unordered_set<std::uint64_t> mine;
      for (const auto& m : l) mine.insert(m.hash);
      for (const auto h : mine) ++owners[h];
    }
    const auto here = here_for(came_from);
    std::vector<Candidate> c;
    for (std::size_t i = 0; i < lists.size(); ++i) {
      if (int(i) == came_from) continue;   // `current`, never a candidate (native_scene_draw.cpp); its textures are in `here` anyway
      Candidate x;
      x.list = i;x.items = lists[i].size();
      x.score = score(lists[i], OwnSamples(lists[i], 32, pre_first, &here), resident, &x.matched);
      x.rarity = Rarity(x.matched, owners);
      c.push_back(std::move(x));
    }
    const auto k = Choose(c, kOwnMatch);
    if (wrong_max) for (const auto& x : c) if (label[x.list] != level) *wrong_max = std::max(*wrong_max, x.score);
    if (chosen_score) *chosen_score = k < 0 ? 0.0 : c[std::size_t(k)].score;
    return k < 0 ? -1 : label[c[std::size_t(k)].list];   // the chosen list's level
  };
  // Samples of a list are a function of the list alone.
  const auto before = OwnSamples(lists[2]);
  lists.push_back(make_list(3, 2, 0, 800));
  check(OwnSamples(lists[2]) == before, "a list's samples do not change when another list is added");
  lists.pop_back();
  // Qualification (score >= kMatch) is a function of the list and the resident textures alone: computed before and after the drift below.
  const auto qualifies = [&](std::size_t i, int level, int came_from) {
    const auto here = here_for(came_from);
    return score(lists[i], OwnSamples(lists[i], 32, true, &here), resident_for(level, came_from), nullptr) >= kOwnMatch;
  };
  std::vector<std::vector<bool>> q0(kLevels, std::vector<bool>(kLevels));
  for (int i = 0; i < kLevels; ++i) for (int level = 0; level < kLevels; ++level) q0[i][level] = qualifies(i, level, (level + 2) % kLevels);
  // Drift: lists that hold another level's textures beside their own (an entry recorded next to the wrong list), added one by one.
  int added = 0;
  double worst_right = 1.0, worst_wrong = 0.0;
  for (int round = 0; round < 24; ++round) {
    const int a = round % kLevels, b = (round * 5 + 1) % kLevels;
    if (a == b) continue;
    auto mixed = make_list(a, b, 0, kOwn / 3);
    for (int k = 0; k < kOwn / 2; ++k) mixed.push_back({tex(b, k), true, false});
    lists.push_back(std::move(mixed));
    label.push_back(a);
    ++added;
    for (int i = 0; i < kLevels; ++i)
      for (int level = 0; level < kLevels; ++level)
        check(qualifies(std::size_t(i), level, (level + 2) % kLevels) == q0[i][level], "a list's qualification does not change when lists are added");
    for (int level = 0; level < kLevels; ++level) {
      double sc = 0.0, wrong = 0.0;
      const int got = pick(level, (level + 2) % kLevels, true, &sc, &wrong);
      char what[200];
      std::snprintf(what, sizeof what, "own-pre: level %d chosen at >= 0.75 with every other level's list <= 0.4 after %d overlapping lists "
                    "(got level %d's list, score %.2f, best wrong %.2f)", level, added, got, sc, wrong);
      check(got == level && sc >= 0.75 && wrong <= 0.4, what);
      worst_right = std::min(worst_right, sc);worst_wrong = std::max(worst_wrong, wrong);
    }
  }
  // A list of shared textures only (the common set and the load screen's, like dp568c-1's 331-item list) is never chosen.
  {
    std::vector<Item> shared;
    for (int k = 0; k < kCommon; ++k) shared.push_back({common(k), true, true});
    for (int k = 0; k < 60; ++k) shared.push_back({loading(k), true, true});
    lists.push_back(shared);
    label.push_back(-1);
    for (int level = 0; level < kLevels; ++level) check(pick(level, (level + 1) % kLevels, true, nullptr) == level, "own-pre: level-specific beats shared");
  }
  // A respawn inside the level we are in (the route's warps): every list of that level is left out with its textures, nothing replays.
  {
    const auto resident = resident_for(2, 2);
    const auto here = here_for(2);
    int qualifying = 0;
    for (std::size_t i = 0; i < lists.size(); ++i)
      qualifying += score(lists[i], OwnSamples(lists[i], 32, true, &here), resident, nullptr) >= kOwnMatch ? 1 : 0;
    check(qualifying == 0, "own-pre: no list qualifies in a gap inside the level we are in");
  }
  // Mode 1 (all items) stays below kMatch in this world, as on the Deck: shown, not required.
  int all_right = 0;
  for (int level = 0; level < kLevels; ++level) all_right += pick(level, (level + 1) % kLevels, false, nullptr) == level ? 1 : 0;
  std::printf("native preconvert select: checks=%u failures=%u (own-pre: lowest right score %.2f, highest wrong %.2f, line %.2f; own-all picked "
              "the right level %d of %d)\n", checks, failures, worst_right, worst_wrong, kOwnMatch, all_right, kLevels);
  return failures ? 1 : 0;
}
