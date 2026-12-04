// The four accesses the fork's codegen dispatched at run time (REX_MM_*) that upstream's MMIO analysis emits as plain
// loads/stores (recomp/config/upstream-mmio-site-probe.toml; merge doc section 7.6). Upstream generation only.
//
// What differs between the generations is only the effective address range:
//   - below 0x7F000000: both do the same plain access;
//   - inside an upstream MMIO block (GPU 0x7FC80000, APU 0x7FEA0000, 64 KiB each): upstream reserves the pages
//     NoAccess, so the plain access faults and the crash report names "GPU|APU register read|write 0x........";
//   - elsewhere in 0x7F000000..0x7FFFFFFF: the fork went through its MMIO handler (no range registered there in
//     the native product: a store was dropped, a load returned an undefined value); upstream accesses the memory.
// upstream_mmio_site_check (default 1): log each site's first execution with its effective address (positive
// evidence that the site ran) and an ERROR for every site whose address falls in the fork's MMIO window; 2 also
// aborts on such an address; 0 skips the probe.
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/mmio.h>

REXCVAR_DEFINE_UINT32(upstream_mmio_site_check, 1, "Diagnostics",
                      "Upstream SDK port: probe the four accesses the fork dispatched as MMIO and upstream emits as "
                      "plain memory (0 off, 1 log first execution + ERROR on an address in 0x7F000000..0x7FFFFFFF, "
                      "2 also abort on such an address)");

namespace {

struct Site {
  std::uint32_t pc;
  std::int32_t offset;
  const char* instruction;
  std::atomic<std::uint64_t> executions{0};
  std::atomic<bool> flagged{false};
};

std::array<Site, 4> g_sites{{{0x823B4F0C, 4, "stw r10,4(r11)"},
                             {0x823B552C, 28, "lwz r11,28(r11)"},
                             {0x823BB5D4, 4, "stw r9,4(r10)"},
                             {0x82411D7C, 0, "lhz r6,0(r11)"}}};

void Check(Site& site, const PPCRegister& base_register) {
  const std::uint32_t mode = REXCVAR_GET(upstream_mmio_site_check);
  if (mode == 0) return;
  const std::uint32_t ea = base_register.u32 + static_cast<std::uint32_t>(site.offset);
  const std::uint64_t n = site.executions.fetch_add(1, std::memory_order_relaxed);
  const bool fork_mmio_window = ea >= 0x7F000000u;
  if (n == 0) {
    REXLOG_INFO("upstream-mmio-site: {:08X} {} first execution ea={:08X} fork_mmio_window={} upstream_mmio_block={}",
                site.pc, site.instruction, ea, fork_mmio_window, rex::ppc::IsMMIOBlockAddress(ea));
  }
  if (fork_mmio_window && !site.flagged.exchange(true, std::memory_order_relaxed)) {
    REXLOG_ERROR("upstream-mmio-site: {:08X} {} ea={:08X} is in the fork's MMIO window (execution {}): the fork "
                 "dispatched it through its MMIO handler, upstream {}",
                 site.pc, site.instruction, ea, n + 1,
                 rex::ppc::IsMMIOBlockAddress(ea) ? "faults on the NoAccess MMIO block (crash report follows)"
                                                  : "reads/writes guest memory");
    if (mode >= 2) std::abort();
  }
}

}  // namespace

void ThpsP8UpstreamMmioSite823B4F0C(PPCRegister& r11) { Check(g_sites[0], r11); }
void ThpsP8UpstreamMmioSite823B552C(PPCRegister& r11) { Check(g_sites[1], r11); }
void ThpsP8UpstreamMmioSite823BB5D4(PPCRegister& r10) { Check(g_sites[2], r10); }
void ThpsP8UpstreamMmioSite82411D7C(PPCRegister& r11) { Check(g_sites[3], r11); }
