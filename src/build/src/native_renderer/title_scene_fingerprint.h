#pragma once
#include <atomic>

namespace thps::native_renderer {
// Whether the prepared scene inputs (index sequence, positions, attributes) and converted textures compute their fingerprint. Each one is an FNV-1a pass over every byte of the data, a
// serial multiply chain of about four cycles a byte, and only the archive verifier (title_scene_archive_verify) ever reads it. In a level that was a large part
// of the guest's draw hook (the indices) and of the conversion pool's CPU (positions and attributes). The live scene path turns them off
// (native_scene_fingerprints); every other user computes them as before. Defined in title_scene_indices.cpp, in exactly one translation unit.
std::atomic<bool>& title_scene_fingerprints();
}
