// The two rexglue SDK generations the translator compiles against (docs/plans/2026-11-16-rexglue-upstream-merge.md
// section 7.6): the fork (thp8-main-*, public <rex/graphics/pipeline/shader/*>, snake_case accessors) and upstream
// (thp8-upstream-*, the sources under src/gpu/xenos/pipeline/shader, CamelCase accessors, rex::gpu / rex::xenos).
// Only names and spellings differ here; every adapter returns the same value the call it replaces returned.
#pragma once

#include <string>

#if __has_include(<rex/graphics/pipeline/shader/spirv_translator.h>)
#define THP8_TRANSLATOR_SDK_UPSTREAM 0
#include <rex/graphics/pipeline/shader/spirv.h>
#include <rex/graphics/pipeline/shader/spirv_profile.h>
#include <rex/graphics/pipeline/shader/spirv_translator.h>
#include <rex/graphics/registers.h>
#include <rex/logging.h>
#include <rex/string/buffer.h>

namespace thp8sdk {
namespace gfx = ::rex::graphics;
namespace xenos = ::rex::graphics::xenos;
namespace reg = ::rex::graphics::reg;
using Shader = gfx::Shader;
using SpirvShader = gfx::SpirvShader;
using SpirvShaderTranslator = gfx::SpirvShaderTranslator;
using SpirvTranslationProfile = gfx::SpirvTranslationProfile;
using StringBuffer = ::rex::string::StringBuffer;
inline void InitQuietLogging() {
  ::rex::LogConfig logging;
  logging.default_level = spdlog::level::off;
  ::rex::InitLogging(logging);
}
inline void AnalyzeUcode(Shader& s, StringBuffer& b) { s.AnalyzeUcode(b); }
inline bool IsUcodeAnalyzed(const Shader& s) { return s.is_ucode_analyzed(); }
inline auto MemExportEMWritten(const Shader& s) { return s.memexport_eM_written(); }
inline const auto& VertexBindings(const Shader& s) { return s.vertex_bindings(); }
inline const auto& ConstantRegisterMap(const Shader& s) { return s.constant_register_map(); }
inline auto WritesInterpolators(const Shader& s) { return s.writes_interpolators(); }
inline auto WritesColorTargets(const Shader& s) { return s.writes_color_targets(); }
inline bool WritesColorTarget(const Shader& s, uint32_t i) { return s.writes_color_target(i); }
inline bool WritesDepth(const Shader& s) { return s.writes_depth(); }
inline bool KillsPixels(const Shader& s) { return s.kills_pixels(); }
inline bool UsesRegisterDynamicAddressing(const Shader& s) { return s.uses_register_dynamic_addressing(); }
inline auto RegisterStaticAddressBound(const Shader& s) { return s.register_static_address_bound(); }
inline const std::string& UcodeDisassembly(const Shader& s) { return s.ucode_disassembly(); }
inline bool ImplicitEarlyZWriteAllowed(const Shader& s) { return s.implicit_early_z_write_allowed(); }
inline bool BindingsReady(const SpirvShader& s) { return s.bindings_ready(); }
inline bool IsValid(const Shader::Translation& t) { return t.is_valid(); }
inline bool HasErrors(const Shader::Translation& t) { return !t.errors().empty(); }
inline const auto& TranslatedBinary(const Shader::Translation& t) { return t.translated_binary(); }
}  // namespace thp8sdk
#define THP8_SYSFLAG_SHIFT_MsaaSamples SpirvShaderTranslator::kSysFlag_MsaaSamples_Shift
#define THP8_SYSFLAG_SHIFT(name) SpirvShaderTranslator::kSysFlag_##name##_Shift

#else
#define THP8_TRANSLATOR_SDK_UPSTREAM 1
#include "gpu/xenos/pipeline/shader/spirv.h"
#include "gpu/xenos/pipeline/shader/spirv_profile.h"
#include "gpu/xenos/pipeline/shader/spirv_translator.h"
#include <rex/logging/log_category.h>
#include <rex/logging/logger.h>
#include <rex/settings_registry.h>
#include <rex/string/text.h>
#include <rex/xenos/register.h>

namespace thp8sdk {
namespace gfx = ::rex::gpu;
namespace xenos = ::rex::xenos;
namespace reg = ::rex::xenos::reg;
using Shader = gfx::Shader;
using SpirvShader = gfx::SPIRVShader;
using SpirvShaderTranslator = gfx::SPIRVShaderTranslator;
using SpirvTranslationProfile = gfx::SpirvTranslationProfile;
using StringBuffer = ::rex::string::StringBuffer;
// The upstream logger needs no set-up (REXLOG_* write through rex::GetLogger()); quiet is log.level=off.
inline void InitQuietLogging() { (void)::rex::GetSettingsRegistry().SetText("log.level", "off"); }
// No dump path: the fork's AnalyzeUcode wrote no dump either.
inline void AnalyzeUcode(Shader& s, StringBuffer& b) { s.AnalyzeUcode(b, std::string()); }
inline bool IsUcodeAnalyzed(const Shader& s) { return s.IsUcodeAnalyzed(); }
inline auto MemExportEMWritten(const Shader& s) { return s.GetMemExportEMWritten(); }
inline const auto& VertexBindings(const Shader& s) { return s.GetVertexBindings(); }
inline const auto& ConstantRegisterMap(const Shader& s) { return s.GetConstantRegisterMap(); }
inline auto WritesInterpolators(const Shader& s) { return s.GetWritesInterpolators(); }
inline auto WritesColorTargets(const Shader& s) { return s.GetWritesColorTargets(); }
inline bool WritesColorTarget(const Shader& s, uint32_t i) { return s.IsColorTargetWritten(i); }
inline bool WritesDepth(const Shader& s) { return s.IsDepthWritten(); }
inline bool KillsPixels(const Shader& s) { return s.DoesKillPixels(); }
inline bool UsesRegisterDynamicAddressing(const Shader& s) { return s.HasRegisterDynamicAddressing(); }
inline auto RegisterStaticAddressBound(const Shader& s) { return s.GetRegisterStaticAddressBound(); }
inline const std::string& UcodeDisassembly(const Shader& s) { return s.GetUcodeDisassembly(); }
inline bool ImplicitEarlyZWriteAllowed(const Shader& s) { return s.IsImplicitEarlyZWriteAllowed(); }
inline bool BindingsReady(const SpirvShader& s) { return s.AreBindingsReady(); }
inline bool IsValid(const Shader::Translation& t) { return t.IsValid(); }
inline bool HasErrors(const Shader::Translation& t) { return !t.GetErrors().empty(); }
inline const auto& TranslatedBinary(const Shader::Translation& t) { return t.GetTranslatedBinary(); }
}  // namespace thp8sdk
#define THP8_SYSFLAG_SHIFT_MsaaSamples SpirvShaderTranslator::kSysFlagMSAASamplesShift
#define THP8_SYSFLAG_SHIFT(name) SpirvShaderTranslator::kSysFlag##name##Shift
#endif
