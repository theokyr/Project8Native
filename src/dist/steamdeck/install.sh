#!/usr/bin/env bash
# Project 8 Native - installer for the Steam Deck (Desktop Mode) and Linux desktops.
#
# Ships at the root of the release archive. Run it from wherever you unpacked the archive:
#
#   ./install.sh              install (or update to) the version in this folder
#   ./install.sh --rollback   switch back to the previously installed version
#   ./install.sh --uninstall  remove the program; saves, settings, game data are kept
#   ./install.sh --help
#
# Layout (the same root the developer tooling uses, recomp/tools/deck_promote.sh):
#
#   ~/.local/opt/thps-p8/
#     <version>/            this archive's program files (marked .p8n-installed, which names the version)
#     current -> <version>  flipped atomically (ln + mv -T)
#     .rollback-target      absolute path of the version --rollback returns to
#     bin/thps-p8-run       the launch wrapper the .desktop entries call
#     game/                 your copied disc data, shared by every version, never removed
#
#   ~/.local/share/project8native/   saves, settings, profiles, logs, caches (owned by you)
#
# Updating is "unpack the new archive, run its install.sh": the previous version stays on disk for
# --rollback; anything older that this installer put there is removed. A directory counts as one this
# installer put there only when its name is a release version (1.0.0, 1.0.0-rc7) and its marker
# names that same version (installers before 1.0.0-rc8 wrote an empty marker: then VERSION must
# match the name). Copies of an installed version under another name (developer stages), and
# current, the rollback target, bin/ and game/ are never removed. Nothing here deletes your data:
# uninstall keeps game/ and the user-data folder, and install never writes to either.
#
# Environment: THPS_P8_ROOT (install root), XDG_DATA_HOME, THPS_P8_MIN_FREE_MB (spare space kept
# after the copy, default 256), THPS_P8_NO_PRUNE=1 (keep every installed version).
set -euo pipefail

ROOT="${THPS_P8_ROOT:-$HOME/.local/opt/thps-p8}"
BIN="$ROOT/bin"
CURRENT="$ROOT/current"
ROLLBACK_RECORD="$ROOT/.rollback-target"
APPS="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
USER_DATA="${THPS_P8_USER_DATA:-${XDG_DATA_HOME:-$HOME/.local/share}/project8native}"
MARK=".p8n-installed"
MARK_HEAD="p8n-installed v2"   # first line of the marker; the second is version=<the directory's name>
# The directory names the installer may ever remove: release versions only (1.0.0, 1.0.0-rc7, 1.2.3+b4).
RELEASE_RE='^[0-9]+\.[0-9]+\.[0-9]+([-+][0-9A-Za-z.]+)*$'
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# One advertised entry: the launcher ("Project 8 Native"). The second "(Launcher)" entry earlier
# builds wrote is removed (only when it is ours: its Exec names this wrapper).
ENTRIES=(thps-p8.desktop)
RETIRED_ENTRIES=(thps-p8-launcher.desktop)

die() { echo "install: $*" >&2; exit 1; }
note() { echo "install: $*"; }
human() { awk -v b="$1" 'BEGIN{ if (b>1073741824) printf "%.1f GiB", b/1073741824; else printf "%.0f MiB", b/1048576 }'; }

usage() { sed -n '2,/^set -/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; }

# Absolute path of a symlink's target, or empty.
resolve() { readlink -f "$1" 2>/dev/null || true; }

write_mark() {  # write_mark DIR VERSION
  printf '%s\nversion=%s\n' "$MARK_HEAD" "$2" > "$1/$MARK.new"
  mv -f "$1/$MARK.new" "$1/$MARK"
}

# ours DIR: true only for a version directory this installer created under this very name. A bench
# or developer copy (cp -a 1.0.0-rc7 rcpass-rc7) carries the marker too, but under another name, so
# it is never ours: the 1.0.0-rc7 installer pruned nine such copies on the Deck.
ours() {
  local d="$1" name
  name="$(basename "$d")"
  [ -d "$d" ] && [ ! -L "$d" ] && [ -f "$d/$MARK" ] && [ ! -L "$d/$MARK" ] || return 1
  case "$name" in current|bin|game|.*) return 1 ;; esac
  [[ "$name" =~ $RELEASE_RE ]] || return 1
  if [ -s "$d/$MARK" ]; then
    [ "$(sed -n 1p "$d/$MARK")" = "$MARK_HEAD" ] && [ "$(sed -n 2p "$d/$MARK")" = "version=$name" ]
  else
    # Marker from an installer before 1.0.0-rc8 (empty): the archive's own VERSION must match the name.
    [ -f "$d/VERSION" ] && [ "$(tr -d '[:space:]' < "$d/VERSION")" = "$name" ]
  fi
}

point_current() {  # point_current DIR: atomic, never leaves `current` missing
  [ ! -e "$CURRENT" ] || [ -L "$CURRENT" ] || die "$CURRENT exists and is not a symlink; refusing to replace it"
  ln -sfn "$1" "$CURRENT.new"
  mv -Tf "$CURRENT.new" "$CURRENT"
  [ "$(resolve "$CURRENT")" = "$(readlink -f "$1")" ] || die "current does not resolve to $1 after the swap"
}

install_support() {  # install_support SRC_DIR: wrapper + icon from a version dir's install/ folder
  local src="$1"
  [ -f "$src/install/thps-p8-run" ] || return 1
  mkdir -p "$BIN"
  install -m 0755 "$src/install/thps-p8-run" "$BIN/thps-p8-run.new"
  mv -f "$BIN/thps-p8-run.new" "$BIN/thps-p8-run"
  if [ -f "$src/install/icon.png" ]; then
    install -m 0644 "$src/install/icon.png" "$ROOT/icon.png"
  fi
}

# Absolute paths, because a .desktop Exec does no shell expansion.
write_entry() {
  local file="$1" name="$2" comment="$3" mode="$4" icon="$ROOT/icon.png"
  [ -f "$icon" ] || icon="applications-games"
  cat > "$APPS/$file.new" <<DESKTOP
[Desktop Entry]
Type=Application
Version=1.1
Name=$name
Comment=$comment
Exec=$BIN/thps-p8-run $mode
Path=$ROOT/current
Icon=$icon
Terminal=false
Categories=Game;
Keywords=Project 8 Native;Tony Hawk;THPS;skate;native;
PrefersNonDefaultGPU=false
SingleMainWindow=true
DESKTOP
  chmod 0644 "$APPS/$file.new"
  mv -f "$APPS/$file.new" "$APPS/$file"
}

retire_entries() {
  local f
  for f in "${RETIRED_ENTRIES[@]}"; do
    if [ -f "$APPS/$f" ] && grep -q "^Exec=$BIN/thps-p8-run " "$APPS/$f"; then rm -f "$APPS/$f"; fi
  done
}

write_entries() {
  mkdir -p "$APPS"
  # The launcher is the entry: first run sets up the disc, every later run lands on Play (one
  # press). `thps-p8-run game` still exists for scripts but is not advertised.
  write_entry thps-p8.desktop "Project 8 Native" \
    "Native port for Tony Hawk's Project 8 (Xbox 360, 2006): set up your disc, change settings, play" launcher
  retire_entries
  if command -v desktop-file-validate >/dev/null 2>&1; then
    local f
    for f in "${ENTRIES[@]}"; do desktop-file-validate "$APPS/$f" || note "warning: $f did not validate"; done
  fi
  if command -v update-desktop-database >/dev/null 2>&1; then update-desktop-database "$APPS" || true; fi
}

free_bytes() { df --output=avail -B1 "$1" | tail -1 | tr -d ' '; }

cmd_install() {
  [ -x "$HERE/thps_p8_gui" ] && [ -x "$HERE/thps_p8_launch" ] && [ -f "$HERE/FILES.sha256" ] && [ -f "$HERE/VERSION" ] ||
    die "$HERE does not look like an unpacked Project 8 Native archive (thps_p8_gui, thps_p8_launch, VERSION, FILES.sha256 expected)"
  [ -f "$HERE/install/thps-p8-run" ] || die "the archive has no install/thps-p8-run"
  local version dest size need free
  version="$(tr -d '[:space:]' < "$HERE/VERSION")"
  [[ "$version" =~ ^[0-9A-Za-z.+_-]{1,64}$ ]] || die "VERSION '$version' is not a safe identifier"
  case "$version" in .|..|current|bin|game) die "VERSION '$version' collides with a reserved name" ;; esac
  dest="$ROOT/$version"

  note "Project 8 Native $version -> $ROOT"
  # Verify the unpack before spending any disk on it (a truncated download or extract).
  (cd "$HERE" && sha256sum --quiet -c FILES.sha256) >/dev/null 2>&1 ||
    die "files in $HERE do not match FILES.sha256 - the archive is damaged or incompletely unpacked; unpack it again"

  mkdir -p "$ROOT"
  if [ -d "$dest" ]; then
    [ -e "$dest/$MARK" ] || die "$dest exists and was not installed by this installer; refusing to touch it"
    if cmp -s "$HERE/FILES.sha256" "$dest/FILES.sha256"; then
      note "$version is already installed; refreshing the launcher entries and the current link"
      ! ours "$dest" || write_mark "$dest" "$version"   # an older installer's empty marker gains the version
    else
      die "$version is already installed with different contents. Version numbers must not be reused; remove $dest yourself if you mean to replace it"
    fi
  else
    # Disk: the copy needs the tree once (temp then rename on one filesystem) plus headroom for
    # the first-launch work that follows; refuse before writing a byte.
    size="$(du -sb --apparent-size "$HERE" | cut -f1)"
    need=$(( size + ${THPS_P8_MIN_FREE_MB:-256} * 1048576 ))
    free="$(free_bytes "$ROOT")"
    [[ "$free" =~ ^[0-9]+$ ]] || die "could not read free space on $ROOT"
    if [ "$free" -lt "$need" ]; then
      die "not enough disk space: $(human "$need") needed on the drive holding $ROOT, $(human "$free") free. Nothing was changed. Free some space (or run with THPS_P8_ROOT pointing at a bigger drive) and try again"
    fi
    local tmp="$ROOT/.install-$version.partial"
    [ ! -e "$tmp" ] || rm -rf "$tmp"
    mkdir -p "$tmp"
    # -a keeps the library symlink chains; this archive has no user data in it.
    if ! cp -a "$HERE/." "$tmp/"; then
      rm -rf "$tmp"
      die "copy failed (disk full?). Nothing was changed"
    fi
    write_mark "$tmp" "$version"
    mv -T "$tmp" "$dest"
  fi

  # Record the rollback target only when this install actually changes what `current` is, so a
  # re-run never makes the rollback point at the version it is about to select.
  local previous
  previous="$(resolve "$CURRENT")"
  if [ -n "$previous" ] && [ "$previous" != "$(readlink -f "$dest")" ] && [ -d "$previous" ]; then
    printf '%s\n' "$previous" > "$ROLLBACK_RECORD"
    note "previous version kept for rollback: $previous"
  fi

  install_support "$dest"
  point_current "$dest"
  write_entries
  prune_old "$dest"

  echo
  note "installed Project 8 Native $version"
  note "  program     $dest (current -> $version)"
  note "  your data   $USER_DATA (created on first launch; never touched by this installer)"
  note "  disc copy   $ROOT/game (made by the launcher's setup)"
  [ -f "$ROLLBACK_RECORD" ] && note "  rollback    ./install.sh --rollback  (returns to $(cat "$ROLLBACK_RECORD"))"
  echo
  note "Open 'Project 8 Native' from the application menu to set up your disc."
  note "Steam Deck: in Desktop Mode, Steam > Games > Add a Non-Steam Game, tick Project 8 Native."
}

# Remove versions this installer created (see ours) that are neither current nor the rollback target.
prune_old() {
  [ "${THPS_P8_NO_PRUNE:-0}" != 1 ] || return 0
  local keep_cur="$1" keep_prev="" now d
  [ -f "$ROLLBACK_RECORD" ] && keep_prev="$(cat "$ROLLBACK_RECORD")"
  now="$(resolve "$CURRENT")"
  for d in "$ROOT"/*/; do
    d="${d%/}"
    ours "$d" || continue                    # dev stages, bench copies, anything else: never ours to remove
    [ "$(readlink -f "$d")" = "$(readlink -f "$keep_cur")" ] && continue
    [ -n "$now" ] && [ "$(readlink -f "$d")" = "$now" ] && continue
    [ -n "$keep_prev" ] && [ "$(readlink -f "$d")" = "$(readlink -f "$keep_prev")" ] && continue
    note "removing superseded version $(basename "$d")"
    rm -rf "$d"
  done
}

cmd_rollback() {
  [ -f "$ROLLBACK_RECORD" ] || die "no previous version is recorded at $ROLLBACK_RECORD; nothing to roll back to"
  local target now
  target="$(cat "$ROLLBACK_RECORD")"
  [ -d "$target" ] || die "the recorded previous version $target is gone"
  now="$(resolve "$CURRENT")"
  [ "$(readlink -f "$target")" != "$now" ] || die "current already is $target"
  point_current "$target"
  # Rolling back again undoes the rollback.
  [ -z "$now" ] || printf '%s\n' "$now" > "$ROLLBACK_RECORD"
  # The wrapper lives outside the version directories, so it follows the version.
  install_support "$target" || note "note: $target carries no wrapper; keeping the installed one"
  write_entries
  note "rolled back: current -> $target"
  [ -z "$now" ] || note "(./install.sh --rollback again returns to $now)"
  note "Your saves and settings were not changed; a newer version may have written files an older one ignores."
}

cmd_uninstall() {
  local d f removed=0
  note "removing the program from $ROOT"
  for f in "${ENTRIES[@]}" "${RETIRED_ENTRIES[@]}"; do
    [ -f "$APPS/$f" ] && grep -q "^Exec=$BIN/thps-p8-run " "$APPS/$f" && { rm -f "$APPS/$f"; removed=1; }
  done
  [ "$removed" = 0 ] || { command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database "$APPS" || true; }
  for d in "$ROOT"/*/; do
    d="${d%/}"
    ours "$d" && { note "removing $(basename "$d")"; rm -rf "$d"; }
  done
  [ -L "$CURRENT" ] && [ ! -e "$CURRENT" ] && rm -f "$CURRENT"   # only when it now dangles: a dev stage may still own it
  rm -f "$ROOT/icon.png"
  if [ ! -e "$CURRENT" ]; then
    rm -f "$BIN/thps-p8-run" "$ROLLBACK_RECORD"
    rmdir "$BIN" 2>/dev/null || true
  fi
  rmdir "$ROOT" 2>/dev/null || true
  echo
  note "uninstalled. Kept, untouched:"
  note "  $USER_DATA  (saves, settings, profiles, caches)"
  [ -d "$ROOT/game" ] && note "  $ROOT/game  (your copied disc data)"
  note "Delete those yourself only if you want everything gone."
}

case "${1:-install}" in
  install|--install) cmd_install ;;
  --rollback|rollback) cmd_rollback ;;
  --uninstall|uninstall) cmd_uninstall ;;
  -h|--help|help) usage ;;
  *) usage >&2; exit 2 ;;
esac
