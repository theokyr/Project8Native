#pragma once

namespace thps {

enum class State {
  kWelcome,
  kPicking,
  kVerifying,
  kExtracting,
  kFailNotDisc,
  kFailWrongBuild,
  kFailNotGame,
  kFailIo,
  kFailNoSpace,
  kCancelled,
  kReady,
  kStarting,
  kDebris,
  kBlocked,
  kSettingsRecovery,
  // The home status check is in flight; the Play section renders "Checking".
  kChecking,
  // Quick start (launcher.quick_start): the short splash before Play starts by
  // itself; B opens the launcher instead.
  kQuickStart,
};

}  // namespace thps
