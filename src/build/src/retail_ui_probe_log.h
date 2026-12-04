#pragma once

#if !defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
#error "Retail UI probing is diagnostic-only"
#endif

#include "retail_ui_probe.h"
#include "retail_ui_draw_capture.h"
#include <rex/cvar.h>
#include <rex/logging.h>
#include <atomic>

REXCVAR_DEFINE_BOOL(retail_ui_geometry_probe, false, "Guest",
                    "Diagnostic only: at most 24 same-owner settings event "
                    "snapshots; no guest calls or input mutation");

namespace thps8::retail_ui {

inline void LogElement(std::uint32_t sequence, const char* relation,
                       std::size_t ordinal, const Element& element) {
  REXLOG_INFO("retail-ui-element: seq={} relation={} ordinal={} status={} "
      "address={:08X} id={:08X} parent={:08X} type={} flags={:08X} "
      "hierarchy_status={} suppression_status={} inherited_suppressed={} "
      "local=({}, {}) global=({}, {}) cached=({}, {}) "
      "dimensions=({}, {}) local_scale=({}, {}) getter_scale=({}, {}) render_scale=({}, {}) "
      "local_extent=({}, {}) getter_extent=({}, {}) render_extent=({}, {}) rotation={} justify=({}, {}) "
      "sprite_clip_status={} sprite_clip=({}, {}, {}, {})",
      sequence, relation, ordinal, StatusName(element.status), element.address,
      element.id, element.parent, element.type, element.flags,
      StatusName(element.hierarchy_status), StatusName(element.suppression_status),
      element.inherited_suppressed,
      element.local_x, element.local_y, element.global_x, element.global_y,
      element.cached_global_x, element.cached_global_y, element.width, element.height,
      element.local_scale_x, element.local_scale_y,
      element.getter_scale_x, element.getter_scale_y,
      element.render_scale_x, element.render_scale_y,
      element.local_width, element.local_height,
      element.getter_width, element.getter_height,
      element.render_width, element.render_height,
      element.rotation, element.justify_x, element.justify_y,
      StatusName(element.sprite_clip_status), element.clip_left, element.clip_top,
      element.clip_width, element.clip_height);
}

inline void LogSnapshot(std::uint32_t event, std::uint32_t target,
                        CheckedRead read) noexcept {
  if (!REXCVAR_GET(retail_ui_geometry_probe)) return;
  static std::atomic<std::uint32_t> admitted{0};
  auto sequence = admitted.load(std::memory_order_relaxed);
  do {
    if (sequence >= 24) return;
  } while (!admitted.compare_exchange_weak(sequence, sequence + 1,
                                          std::memory_order_relaxed));
  ++sequence;
  try {
    const auto snapshot = Capture(read, nullptr, target);
    uint32_t root_id = 0;
    if (snapshot.lookup_status == Status::Complete &&
        snapshot.ancestry_status == Status::Complete) {
      const auto& root = snapshot.ancestor_count ? snapshot.ancestry[snapshot.ancestor_count - 1]
                                                 : snapshot.element;
      if (root.hierarchy_status == Status::Complete && root.parent == 0) root_id = root.id;
    }
    ArmDrawCapture(sequence, root_id);
    REXLOG_INFO("retail-ui-mapping: seq={} status={} origin=({}, {}) multiplier={} "
        "draw_dimensions=({}, {}) scissor_dimensions=({}, {})",
        sequence, StatusName(snapshot.mapping_status), snapshot.ui_origin_x,
        snapshot.ui_origin_y, snapshot.ui_multiplier, snapshot.draw_width,
        snapshot.draw_height, snapshot.scissor_width, snapshot.scissor_height);
    REXLOG_INFO("retail-ui-snapshot: seq={} event={:08X} target={:08X} status={} "
        "lookup={} scalar_status={} scalar={} children_status={} children={} "
        "ancestry_status={} ancestors={} focus={} focus_status=({},{},{},{})",
        sequence, event, target, StatusName(snapshot.disposition),
        StatusName(snapshot.lookup_status), StatusName(snapshot.scalar_status),
        snapshot.position_scalar, StatusName(snapshot.children_status), snapshot.child_count,
        StatusName(snapshot.ancestry_status), snapshot.ancestor_count, snapshot.focus_count,
        StatusName(snapshot.focus_status[0]), StatusName(snapshot.focus_status[1]),
        StatusName(snapshot.focus_status[2]), StatusName(snapshot.focus_status[3]));
    LogElement(sequence, "target", 0, snapshot.element);
    for (std::size_t i = 0; i < snapshot.child_count; ++i)
      LogElement(sequence, "child", i, snapshot.children[i]);
    for (std::size_t i = 0; i < snapshot.ancestor_count; ++i)
      LogElement(sequence, "ancestor", i, snapshot.ancestry[i]);
    for (std::size_t i = 0; i < snapshot.focus_count; ++i) {
      const auto& focus = snapshot.focus[i];
      REXLOG_INFO("retail-ui-focus: seq={} ordinal={} slot={} id={:08X} exclusion={}",
          sequence, i, focus.slot, focus.id, focus.exclusion);
    }
  } catch (...) {
    // Diagnostics never alter the already-completed retail result.
  }
}

}  // namespace thps8::retail_ui
