#!/system/bin/sh
# These functions also run under host sh with injected key events in tests.
piano_fail() { ui_print "! $*"; return 1; }
piano_read_key() {
  command -v getevent >/dev/null && command -v timeout >/dev/null || return 1
  deadline=$(($(date +%s) + 30))
  while :; do
    remaining=$((deadline - $(date +%s)))
    [ "$remaining" -gt 0 ] || return 1
    event=$(timeout "$remaining" getevent -qlc 1 2>/dev/null) || return 1
    case "$event" in
      *KEY_VOLUMEUP*DOWN*|*" 0001 0073 00000001"*) echo up; return ;;
      *KEY_VOLUMEDOWN*DOWN*|*" 0001 0072 00000001"*) echo down; return ;;
    esac
  done
}
piano_choose_boot_install() {
  ui_print "音量＋：安装或更新 SunUEFI 引导。"
  ui_print "音量－：只安装引导助手，不修改 BOOT。"
  ui_print "30 秒未选择时，只安装引导助手。"
  key=$(piano_read_key) || key=down
  if [ "$key" = up ]; then
    ui_print "已选择安装或更新引导。"
    return 0
  fi
  ui_print "已选择只安装引导助手，可稍后在维护页安装引导。"
  return 1
}
piano_find_esp() {
  piano_module=${MODPATH:-${MODDIR:-}}
  piano_tool="$piano_module/bin/piano-storage"
  if [ -x "$piano_tool" ]; then
    piano_result=$("$piano_tool" find-esp 2>/dev/null) || return 1
    piano_device=$(printf '%s\n' "$piano_result" |
      sed -n 's/.*"device":"\([^"]*\)".*/\1/p')
    case "$piano_device" in
      /dev/block/sd[a-z][0-9]*) [ -b "$piano_device" ] && printf '%s\n' "$piano_device" && return 0 ;;
    esac
    return 1
  fi
  [ -b /dev/block/by-name/sunuefi_esp ] || return 1
  readlink -f /dev/block/by-name/sunuefi_esp
}
piano_find_root() {
  piano_module=${MODPATH:-${MODDIR:-}}
  piano_tool="$piano_module/bin/piano-storage"
  if [ -x "$piano_tool" ]; then
    piano_device=$("$piano_tool" find-root 2>/dev/null) || return 1
    case "$piano_device" in
      /dev/block/sd[a-z][0-9]*) [ -b "$piano_device" ] && printf '%s\n' "$piano_device" && return 0 ;;
    esac
    return 1
  fi
  [ -b /dev/block/by-name/sunuefi_root ] || return 1
  readlink -f /dev/block/by-name/sunuefi_root
}
piano_partition_state() {
  esp=0; root=0
  [ -e "$1/sunuefi_esp" ] && esp=1
  [ -n "$(piano_find_esp 2>/dev/null || true)" ] && esp=1
  [ -e "$1/sunuefi_root" ] && root=1
  [ -n "$(piano_find_root 2>/dev/null || true)" ] && root=1
  case "$esp:$root" in
    1:1) echo existing ;; 0:0) echo absent ;; *) echo incomplete; return 1 ;;
  esac
}
piano_linux_available() {
  [ "$(piano_partition_state /dev/block/by-name)" = existing ] || {
    piano_fail "Linux requires an installed SunUEFI ESP and a Linux root partition."; return 1;
  }
}
piano_auxos_available() (
  esp=$(piano_find_esp) || exit 1
  dir=$(mktemp -d "$MODPATH/.esp-auxos.XXXXXX") || exit 2
  mounted=false
  trap '[ "$mounted" = false ] || umount "$dir"; rmdir "$dir"' EXIT
  mount -t vfat -o ro,nosuid,nodev,noexec "$esp" "$dir" 2>/dev/null || exit 2
  mounted=true
  [ -f "$dir/EFI/AuxiliaryOS/AuxOsBoot.efi" ] || exit 1
)
piano_android_grow_ready() (
  tool=${MODDIR:-${MODPATH:-}}/bin/piano-resize-f2fs
  [ -x "$tool" ] && "$tool" early-status >/dev/null 2>&1 || return 1
  for rc in /metadata/vold/ksu/modules.rc /metadata/watchdog/ksu/modules.rc /metadata/ksu/modules.rc; do
    if [ -s "$rc" ]; then
      grep -qx 'import /metadata/sunuefi/storage-early.rc' "$rc"
      return
    fi
  done
  return 1
)
piano_esp_arm64_application() (
  # Identify PE32+ ARM64 EFI applications; firmware validates the full image.
  kind=${3:-loader}
  file=$(readlink -f "$2") || exit 2
  case "$file" in "$1"/*) ;; *) exit 1 ;; esac
  size=$(stat -c %s "$file") || exit 2
  [ "$size" -ge 64 ] || exit 1
  bytes=$(od -An -v -tx1 -N64 "$file") || exit 2
  set -- $bytes
  [ "$#" -eq 64 ] && [ "$1$2" = 4d5a ] || exit 1
  shift 60
  pe=$((0x$1 | (0x$2 << 8) | (0x$3 << 16) | (0x$4 << 24)))
  [ "$pe" -ge 64 ] && [ "$((pe + 94))" -le "$size" ] || exit 1
  bytes=$(od -An -v -tx1 -j "$pe" -N94 "$file") || exit 2
  set -- $bytes
  [ "$#" -eq 94 ] && [ "$1$2$3$4$5$6" = 5045000064aa ] || exit 1
  sections=$((0x$7 | (0x$8 << 8)))
  shift 20
  optional=$((0x$1 | (0x$2 << 8)))
  shift 4
  [ "$1$2" = 0b02 ] || exit 1
  shift 68
  [ "$1$2" = 0a00 ] || exit 1
  [ "$kind" = uki ] || exit 0

  # A UKI contains a Linux payload section. An EFI tool can share its suffix.
  section=$((pe + 24 + optional))
  [ "$optional" -ge 70 ] && [ "$sections" -le 96 ] &&
    [ "$((section + 40 * sections))" -le "$size" ] || exit 1
  while [ "$sections" -gt 0 ]; do
    bytes=$(od -An -v -tx1 -j "$section" -N24 "$file") || exit 2
    set -- $bytes
    [ "$#" -eq 24 ] || exit 1
    if [ "$1$2$3$4$5$6$7$8" = 2e6c696e75780000 ]; then
      shift 16
      length=$((0x$1 | (0x$2 << 8) | (0x$3 << 16) | (0x$4 << 24)))
      shift 4
      offset=$((0x$1 | (0x$2 << 8) | (0x$3 << 16) | (0x$4 << 24)))
      [ "$length" -gt 0 ] && [ "$offset" -ge "$((section + 40 * sections))" ] &&
        [ "$offset" -le "$size" ] && [ "$length" -le "$((size - offset))" ]
      exit "$?"
    fi
    section=$((section + 40))
    sections=$((sections - 1))
  done
  exit 1
)

# Check the ARM64 fallback, conventional Linux loaders and versioned UKIs.
# Boot order and loader configuration belong to firmware and the boot manager.
# Return 1 for no candidate and 2 if inspection could not be completed.
piano_esp_linux_present() (
  root=$(readlink -f "$1") || exit 2
  [ -d "$root" ] && [ -r "$root" ] && [ -x "$root" ] || exit 2
  efi=$root/EFI
  [ -d "$efi" ] || exit 1
  [ -r "$efi" ] && [ -x "$efi" ] || exit 2
  result=1
  for directory in "$efi"/*; do
    [ -d "$directory" ] || continue
    if [ ! -r "$directory" ] || [ ! -x "$directory" ]; then
      result=2
      continue
    fi
    for entry in "$directory"/*.[Ee][Ff][Ii]; do
      [ -f "$entry" ] || continue
      kind=loader
      case "${directory##*/}/${entry##*/}" in
        [Ll][Ii][Nn][Uu][Xx]/*) kind=uki ;;
        [Bb][Oo][Oo][Tt]/[Bb][Oo][Oo][Tt][Aa][Aa]64.[Ee][Ff][Ii] | \
        [Ss][Yy][Ss][Tt][Ee][Mm][Dd]/[Ss][Yy][Ss][Tt][Ee][Mm][Dd]-[Bb][Oo][Oo][Tt][Aa][Aa]64.[Ee][Ff][Ii] | \
        */[Gg][Rr][Uu][Bb][Aa][Aa]64.[Ee][Ff][Ii] | */[Ss][Hh][Ii][Mm][Aa][Aa]64.[Ee][Ff][Ii]) ;;
        *) continue ;;
      esac
      if piano_esp_arm64_application "$root" "$entry" "$kind"; then
        exit 0
      elif [ "$?" -eq 2 ]; then
        result=2
      fi
    done
  done
  exit "$result"
)
piano_check_bootloader() {
  [ "$(getprop ro.boot.flash.locked)" = 0 ] && return 0
  [ "${PIANO_CONFIRMED_UNVERIFIED_BOOTLOADER:-}" = 1 ] && return 0
  # Root managers do not all display a child process's stderr. Publish the
  # confirmation through their installer UI before the native key reader waits.
  ui_print "无法确认 BL 已解锁，可能启用了状态伪装模块。"
  ui_print "若实际未解锁、只有临时 Root，写入引导可能导致设备无法启动。"
  ui_print "确认实际已解锁后，松开音量键，在 30 秒内按下并松开三次音量下。"
  ui_print "按音量上取消；超时不写入 BOOT。"
  "$MODPATH/bin/piano-boot-repack" confirm-bootloader || return 1
  # Private to this operation and its child tools; never saved across boots or
  # later WebUI requests, and never used to bypass any other identity check.
  PIANO_CONFIRMED_UNVERIFIED_BOOTLOADER=1
  export PIANO_CONFIRMED_UNVERIFIED_BOOTLOADER
}
piano_boot_source_warning() {
  if grep -Eq '"boot_source_confirm_required"[[:space:]]*:[[:space:]]*true' "$1"; then
    ui_print "当前 BOOT 的 AVB 摘要缺失或不一致，可能装有自定义 GKI 或被 Root 工具修改。"
    ui_print "安装会保留当前内核，不换回原厂；完整还原检查通过后会请求实体音量键确认。"
    ui_print "确认这是目前正常启动 Android 所用的 BOOT 后，按下并松开三次音量下继续。"
    ui_print "按音量上取消；30 秒未完成则退出，尚未写入 BOOT。"
  fi
}
piano_current_identity() {
  [ "$(getprop ro.product.device)" = piano ] || piano_fail "Only piano is supported." || return
  slot=$(getprop ro.boot.slot_suffix)
  case "$slot" in _a|_b) ;; *) piano_fail "Cannot identify the current Android slot."; return 1 ;; esac
  bootdev="/dev/block/by-name/boot$slot"
  [ -b "$bootdev" ] || { piano_fail "The active BOOT partition is unavailable."; return 1; }
  rom_fingerprint=$(getprop ro.build.fingerprint)
  boot_fingerprint=$(getprop ro.bootimage.build.fingerprint)
  if [ "${1:-}" = install ] && [ "$(getprop sys.boot_completed)" != 1 ]; then
    piano_fail "Install only after the current Android ROM has booted normally."; return 1
  fi
  return 0
}
piano_json_theme() {
  case ${1:-} in
    *'"theme":"dark"'*) printf 'dark\n' ;;
    *) printf 'light\n' ;;
  esac
}

piano_theme_file_mode() (
  file=${1:-}
  [ -n "$file" ] && [ -r "$file" ] || { echo light; return 0; }
  value=$(awk '
    {
      line = $0
      sub(/\r$/, "", line)
      sub(/^[ \t]*/, "", line)
      sub(/[ \t]*$/, "", line)
      if (line ~ /^#/ || line ~ /^\/\//) next
      if (line == "gui {") { in_gui = 1; next }
      if (in_gui && line == "}") { in_gui = 0; next }
      if (line ~ /^gui\.dark[ \t]*=/) {
        value = line
      } else if (in_gui && line ~ /^dark[ \t]*=/) {
        value = line
      } else {
        next
      }
      sub(/^[^=]*=[ \t]*/, "", value)
      sub(/[ \t]*$/, "", value)
      if (value ~ /^".*"$/ || (substr(value,1,1) == sprintf("%c",39) && substr(value,length(value),1) == sprintf("%c",39)))
        value = substr(value,2,length(value)-2)
      last = tolower(value)
    }
    END { print last }
  ' "$file" 2>/dev/null) || { echo light; return 0; }
  case "$value" in true|yes|on|1) echo dark ;; *) echo light ;; esac
)

piano_theme_write_file() (
  file=${1:-}; mode=${2:-}
  case "$mode" in light) value=false ;; dark) value=true ;; *) return 2 ;; esac
  [ -n "$file" ] || return 2
  case "$file" in
    */*) dir=${file%/*}; [ -n "$dir" ] || dir=/ ;;
    *) dir=. ;;
  esac
  mkdir -p "$dir" || return 1
  tmp="$dir/.simpleinit.uefi.cfg.tmp.$$"
  rm -f "$tmp" || return 1
  if [ -f "$file" ]; then
    awk '/^[ \t]*gui\.dark[ \t]*=/ { next } { print }' "$file" > "$tmp" ||
      { rm -f "$tmp"; return 1; }
  else
    printf '%s\n' '# -*- coding: utf-8 -*-' '##' \
      '## Simple Init Configuration Store For UEFI' '##' '' > "$tmp" ||
      { rm -f "$tmp"; return 1; }
  fi
  printf 'gui.dark = %s\n' "$value" >> "$tmp" || { rm -f "$tmp"; return 1; }
  chmod 0600 "$tmp" 2>/dev/null || :
  [ "$(piano_theme_file_mode "$tmp")" = "$mode" ] || { rm -f "$tmp"; return 1; }
  sync 2>/dev/null || :
  if ! mv -f "$tmp" "$file"; then rm -f "$tmp"; return 1; fi
  sync 2>/dev/null || :
  [ "$(piano_theme_file_mode "$file")" = "$mode" ]
)

piano_fdt_u32() {
  piano_fdt_bytes=$(od -An -v -tx1 -j "$2" -N4 "$1" 2>/dev/null | tr -d '[:space:]') || return 1
  [ "${#piano_fdt_bytes}" -eq 8 ] || return 1
  printf '%s\n' "$((0x$piano_fdt_bytes))"
}

piano_auxos_clean_runtime_fdt() {
  piano_fdt=$(realpath "$1" 2>/dev/null) || return 1
  piano_strings=$2
  [ -f "$piano_fdt" ] && [ ! -L "$piano_fdt" ] && [ -n "$piano_strings" ] || return 2
  piano_total=$(piano_fdt_u32 "$piano_fdt" 4) || return 1
  piano_size=$(stat -c %s "$piano_fdt") || return 1
  piano_strings_off=$(piano_fdt_u32 "$piano_fdt" 12) || return 1
  piano_strings_len=$(piano_fdt_u32 "$piano_fdt" 32) || return 1
  [ "$piano_size" -eq "$piano_total" ] && [ "$piano_strings_off" -ge 40 ] &&
    [ "$piano_strings_len" -gt 0 ] && [ "$piano_strings_off" -le "$piano_total" ] &&
    [ "$piano_strings_len" -le "$((piano_total - piano_strings_off))" ] || return 1
  dd if="$piano_fdt" of="$piano_strings" bs=1 skip="$piano_strings_off" \
    count="$piano_strings_len" 2>/dev/null || return 1
  for piano_prop in linux,initrd-start linux,initrd-end kaslr-seed rng-seed \
    linux,elfcorehdr linux,usable-memory-range linux,ima-kexec-buffer \
    linux,kexec-dm-crypt-keys bootargs; do
    piano_offsets=$(grep -a -o -b -- "$piano_prop" "$piano_strings" 2>/dev/null |
      sed -n 's/^\([0-9][0-9]*\):.*/\1/p')
    for piano_rel in $piano_offsets; do
      case "$piano_rel" in ''|*[!0-9]*) return 1 ;; esac
      printf x | dd of="$piano_fdt" bs=1 seek="$((piano_strings_off + piano_rel))" \
        count=1 conv=notrunc 2>/dev/null || return 1
    done
  done
  return 0
}

piano_auxos_runtime_cmdline() {
  piano_cmd=$1
  piano_slot=$2
  piano_serial=$3
  piano_proc_cmdline=${4:-/proc/cmdline}
  piano_tokens=
  [ -r "$piano_proc_cmdline" ] && piano_tokens=$(tr ' ' '\n' < "$piano_proc_cmdline" 2>/dev/null || true)
  if [ -z "$piano_slot" ]; then
    piano_slot=$(printf '%s\n' "$piano_tokens" |
      sed -n 's/^androidboot\.slot_suffix=//p' | head -n 1)
  fi
  if [ -z "$piano_serial" ]; then
    piano_serial=$(printf '%s\n' "$piano_tokens" |
      sed -n 's/^androidboot\.serialno=//p' | head -n 1)
  fi
  piano_display=$(printf '%s\n' "$piano_tokens" |
    sed -n 's/^msm_drm\.dsi_display0=//p' | head -n 1)
  case "$piano_slot" in ''|_[a-z]) ;; *) piano_slot= ;; esac
  case "$piano_serial" in ''|*[!A-Za-z0-9._:-]*) piano_serial= ;; esac
  case "$piano_display" in ''|*[!A-Za-z0-9._:,-]*) piano_display= ;; esac
  if [ -n "$piano_slot" ]; then piano_cmd="$piano_cmd androidboot.slot_suffix=$piano_slot"; fi
  if [ -n "$piano_serial" ]; then piano_cmd="$piano_cmd androidboot.serialno=$piano_serial"; fi
  if [ -n "$piano_display" ]; then piano_cmd="$piano_cmd msm_drm.dsi_display0=$piano_display"; fi
  printf '%s\n' "$piano_cmd"
}

piano_check_payload() {
  [ "$PIANO_POLICY_SCHEMA" = 1 ] && [ "$PIANO_INTERFACE_VERSION" = 1 ] &&
  [ "$PIANO_DEVICE_PASSTHROUGH_VERIFIED" = true ] &&
  [ "$PIANO_REQUEST_HANDLING_VERIFIED" = true ] &&
  [ "$PIANO_STANDARD_RECOVERY_PRESERVED" = true ] || {
    piano_fail "Android passthrough, persistent request handling or stock Recovery remain unverified."; return 1;
  }
  (cd "$MODPATH" && sha256sum -c payload.sha256 >/dev/null 2>&1) || {
    piano_fail "Module payload hashes differ."; return 1;
  }
  [ -x "$MODPATH/bin/piano-boot-repack" ] || {
    piano_fail "The validated ARM64 repacker is missing."; return 1;
  }
  "$MODPATH/bin/piano-boot-repack" status --interface-version 1 --policy "$MODPATH/policy.json" --require-ready || {
    piano_fail "The native repacker refused readiness."; return 1;
  }
}
