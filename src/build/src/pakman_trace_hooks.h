// Measurement (pakman_trace): the zone-streaming script commands, with their parameters, as the title calls them.
//
// A raw `cheat_warp_pos` moves the skater but leaves the destination zone at its far LOD shell: the factory and the Capitol interiors stay unloaded.
// Each zone ships as z_<zone>.pak plus z_<zone>_lod.pak (DATA/COMPRESSED/ZONES), and the only QB script that names SetPakManCurrent is a wrapper,
// so the streaming is driven from the engine's side. These hooks log what the title itself calls when the skater rides from one zone into another,
// so a warp can make the same calls. Handler addresses are the script-command table's (recomp/tools/script_commands.py).
//
// A command handler is `bool f(CStruct* params, CScript* script)`. The CStruct's head component is its second word (+4; measured: the first points
// into the component pool). A component keeps its type at +1, its key checksum at +4, its value at +8 and the next component at +12 (measured, and
// the retail adders store key and value there; see dev_cheats.h). Keys are printed as checksums and named offline from the disc's .dbg tables.
#pragma once

#include <string>

#include <format>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "engine_mesh_verify.h"
#include "guest_probe.h"

REXCVAR_DEFINE_BOOL(pakman_trace, false, "Native",
                    "Measurement: log the zone-streaming script commands (SetPakManCurrent, CreatePakManMap, LoadPak, ...) with their parameters.");

namespace thps::pakman_trace {

inline std::string DescribeStruct(uint32_t address) {
  std::string text;
  uint32_t component = 0;
  if (!address || !probe::ReadU32(address + 4, component)) return "(no params)";
  for (int i = 0; component != 0 && i < 24; ++i) {
    uint8_t type = 0;
    uint32_t key = 0, value = 0, next = 0;
    if (!probe::ReadU8(component + 1, type) || !probe::ReadU32(component + 4, key) || !probe::ReadU32(component + 8, value) ||
        !probe::ReadU32(component + 12, next))
      break;
    text += std::format(" {:08X}:t{}=", key, type);
    std::string string_value;
    if (type == 3 && probe::ReadCString(value, string_value, 64)) text += "\"" + string_value + "\"";
    else if (type == 2) {
      float f = 0;
      std::memcpy(&f, &value, sizeof f);
      text += std::format("{:.3f}", f);
    } else
      text += std::format("{:08X}", value);
    component = next;
  }
  return text.empty() ? "(empty)" : text;
}

// The raw words of the struct and of what each of its first words points at, so the layout is read from the data rather than assumed.
inline std::string RawWords(uint32_t address) {
  std::string text = std::format(" raw@{:08X}:", address);
  for (uint32_t k = 0; k < 4; ++k) {
    uint32_t word = 0;
    if (!probe::ReadU32(address + 4 * k, word)) break;
    text += std::format(" {:08X}", word);
    if (word >= 0x40000000u) {
      text += "[";
      for (uint32_t j = 0; j < 6; ++j) {
        uint32_t inner = 0;
        if (!probe::ReadU32(word + 4 * j, inner)) break;
        text += std::format("{}{:08X}", j ? " " : "", inner);
      }
      text += "]";
    }
  }
  return text;
}

inline void Log(const char* command, uint32_t params) {
  if (!REXCVAR_GET(pakman_trace)) return;
  REXLOG_INFO("pakman trace: {}{}{}", command, DescribeStruct(params), RawWords(params));
}

}  // namespace thps::pakman_trace

#define THPS_PAKMAN_TRACE_HOOK(address, name)          \
  REX_HOOK_RAW(sub_##address) {                         \
    REX_FUNC_PROLOGUE();                                \
    thps::pakman_trace::Log(name, ctx.r3.u32);          \
    __imp__sub_##address(ctx, base);                    \
    thps::engine_mesh_verify::NoteZoneEvent();          \
    if (REXCVAR_GET(pakman_trace))                      \
      REXLOG_INFO("pakman trace: {} -> {}", name, ctx.r3.u32); \
  }

THPS_PAKMAN_TRACE_HOOK(821FDFF0, "SetPakManCurrent")
THPS_PAKMAN_TRACE_HOOK(821FDAD0, "CreatePakManMap")
THPS_PAKMAN_TRACE_HOOK(821FE3D8, "DestroyPakManMap")
THPS_PAKMAN_TRACE_HOOK(821FC238, "EnablePakManStreaming")
THPS_PAKMAN_TRACE_HOOK(821FC250, "DisablePakManStreaming")
THPS_PAKMAN_TRACE_HOOK(821C7C40, "ZoneLoadedAndParsed")
THPS_PAKMAN_TRACE_HOOK(821CAA30, "DestroyZoneEntities")
THPS_PAKMAN_TRACE_HOOK(821C7DF0, "LoadNodeArray")
THPS_PAKMAN_TRACE_HOOK(821CB078, "NodeArrayManLoad")
THPS_PAKMAN_TRACE_HOOK(821C8008, "NodeArrayManUnload")
