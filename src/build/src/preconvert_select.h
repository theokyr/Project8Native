#pragma once
// native_texture_preconvert_own_samples (entry-cost round 3, 2026-11-07): which preconvert list a level entry replays, chosen by a rule that
// adding another list cannot change.
//
// The original rule sampled each list from the source hashes no other list holds. On the bench profile (player534h, 2026-11-06 19:00 on) new
// lists that shared cretepark's textures shrank cretepark's exclusive pool below 16, its samples moved onto textures shared with other levels,
// its score fell from 0.91-1.00 to 0.84 (kMatch 0.85) and it never replayed again (cretepark entry ~2 -> ~7 lost; and with every window texture
// held by some list, nothing was recorded to repair it). Here a list's samples are spread over its own hashed items (mode 1: all of them; mode 2:
// its pre-entry ones when it has eight or more, as before), deduplicated by hash, and depend on nothing but the list and what was resident at the last entry (left out: it says nothing about the coming level);
// which lists qualify (score >= kMatch) is therefore stable under any addition of other lists. Among several qualifying lists the one replayed has the rarest matched samples (the sum of 1 / the number of
// lists holding each: the level-specific list rather than a list of shared textures), then the highest score, then the most items. Exact either way:
// a replay only prepares cache entries, and the cache re-checks every entry's guest bytes at its first draw.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace thps::preconvert_select {

struct Item {
  std::uint64_t hash = 0;
  bool hashed = false;
  bool pre = false;
};

// Up to `max` indices into `items`, spread evenly over the list's own hashed items, one per distinct hash.
// pre_first: today's choice of the pre-entry items when there are >= 8 (mode 2); otherwise every hashed item (mode 1: the level's own textures,
// whose guest bytes are loaded during the load screen whether or not they were drawn there).
// exclude: the hashes found resident 1 s after the last entry (native_scene_draw's note_here): the level we are in - every list of it (dp568b-1:
// excluding only the replayed list, the level's other list E4BA won cretepark's gap) - and the common set, still loaded in the gap and evidence
// for no coming level, are not sampled; a list with fewer than 8 items left is not scored (a list of the level we are in, or of shared textures).
inline std::vector<std::size_t> OwnSamples(const std::vector<Item>& items, std::size_t max = 32, bool pre_first = false,
                                           const std::unordered_set<std::uint64_t>* exclude = nullptr) {
  std::size_t pre = 0;
  for (const auto& m : items) pre += (m.hashed && m.pre) ? 1u : 0u;
  const bool pre_only = pre_first && pre >= 8u;
  std::vector<std::size_t> pool;
  std::unordered_set<std::uint64_t> seen;
  for (std::size_t k = 0; k < items.size(); ++k)
    if (items[k].hashed && (!pre_only || items[k].pre) && !(exclude && exclude->count(items[k].hash)) && seen.insert(items[k].hash).second)
      pool.push_back(k);
  std::vector<std::size_t> out;
  if (exclude && pool.size() < 8u) return out;
  const std::size_t n = std::min(max, pool.size());
  for (std::size_t j = 0; j < n; ++j) out.push_back(pool[j * pool.size() / n]);
  return out;
}

// The qualifying score under own samples. With the leaving level's (resident) textures left out of the samples, what remains of a list is its own
// level's early textures plus a few stale ones of whatever level was recorded before it: the coming level's list keeps ~0.8-0.95 (the stale
// ones fail), every other level's list falls toward 0 (its early textures are not loaded), so the line sits in a wide gap, not at the edge
// of the true list's spread as 0.85 did under today's samples (dp568-1: 0.84).
constexpr double kOwnMatch = 0.6;

struct Candidate {
  std::size_t list = 0;
  double score = 0.0;
  std::vector<std::uint64_t> matched;   // the hashes of the list's samples that matched now
  std::size_t items = 0;
  double rarity = 0.0;                  // Rarity(matched, owners): how level-specific the matched samples are
};

// Sum over the matched samples of 1 / (the number of lists holding that hash): the common set (loading screen, skater, HUD), which every
// list holds, adds almost nothing; a level's own textures, held by that level's few lists, add the most.
inline double Rarity(const std::vector<std::uint64_t>& matched, const std::unordered_map<std::uint64_t, std::uint32_t>& owners) {
  double r = 0.0;
  for (const auto h : matched) {
    const auto f = owners.find(h);
    r += 1.0 / double(f == owners.end() || f->second == 0u ? 1u : f->second);
  }
  return r;
}

// The qualifying candidate to replay (index into `candidates`), or -1 when none reaches kMatch: the highest rarity, then score, then items.
inline std::int64_t Choose(const std::vector<Candidate>& candidates, double k_match) {
  std::int64_t best = -1;
  for (std::size_t i = 0; i < candidates.size(); ++i) {
    const auto& a = candidates[i];
    if (a.score < k_match) continue;
    if (best < 0) {best = std::int64_t(i);continue;}
    const auto& b = candidates[std::size_t(best)];
    const double eps = 1e-9;
    if (a.rarity > b.rarity + eps || (a.rarity > b.rarity - eps && (a.score > b.score || (a.score == b.score && a.items > b.items))))
      best = std::int64_t(i);
  }
  return best;
}

}  // namespace thps::preconvert_select
