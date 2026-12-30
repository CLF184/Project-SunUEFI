#!/system/bin/sh
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Convert a user-selected AuxOS APK or AuxOS boot image into the ESP AuxOsBoot.efi. The WebUI
# supplies only the selected file name as UTF-8 hex and its byte length.
set -eu
MODDIR=${0%/*}
ui_print() { echo "$*" >&2; }
. "$MODDIR/common.sh"
if [ "${1:-}" = --module-image ]; then
  image="$MODDIR/auxos/AuxiliaryOS.img"
  [ -f "$image" ] || exit 1
  log=/dev/null
else
name_hex=${1:-}
bytes=${2:-}
case "$name_hex" in ''|*[!0-9a-f]*) echo '所选文件名无效。' >&2; exit 2 ;; esac
case "$bytes" in ''|*[!0-9]*) echo '所选镜像容量无效。' >&2; exit 2 ;; esac
[ "${#name_hex}" -le 510 ] || { echo '所选文件名过长。' >&2; exit 2; }
fi
[ "$(id -u)" = 0 ] || { echo '需要 Root 权限。' >&2; exit 1; }
[ "$(getprop ro.product.device)" = piano ] || { echo '此工具只支持小米平板 8 Pro。' >&2; exit 1; }
piano_current_identity
tool="$MODDIR/bin/piano-auxos-efi"
template="$MODDIR/auxos/AuxOsBootTemplate.efi"
repack="$MODDIR/bin/piano-boot-repack"
policy="$MODDIR/policy.json"
state="$MODDIR/install-state.json"
[ -x "$tool" ] || { echo 'AuxOS 转换组件未安装，请更新模块。' >&2; exit 1; }
[ -f "$template" ] || { echo 'AuxOS 模板缺失，请更新模块。' >&2; exit 1; }
[ -x "$repack" ] || { echo '引导写入组件未安装，请更新模块。' >&2; exit 1; }
[ -f "$policy" ] && [ -f "$state" ] || { echo '当前引导尚未由本模块安装，无法切换 AuxOS。' >&2; exit 1; }
if [ "${1:-}" != --module-image ]; then
if command -v xxd >/dev/null 2>&1; then
  filename=$(printf '%s' "$name_hex" | xxd -r -p) || { echo '文件名解码失败。' >&2; exit 2; }
elif command -v busybox >/dev/null 2>&1; then
  filename=$(printf '%s' "$name_hex" | busybox xxd -r -p) || { echo '文件名解码失败。' >&2; exit 2; }
else
  echo '缺少文件名解码工具。' >&2; exit 1
fi
[ -n "$filename" ] || exit 2
log=/sdcard/Download/SunUEFI-auxos-install.log
printf 'file=%s bytes=%s\n' "$filename" "$bytes" > "$log" 2>/dev/null || true
# Use the same search root and depth as the storage image picker. Both start
# at the shared storage root, do not follow directory symlinks and require one
# exact name-and-size match.
if [ -d /sdcard ]; then
  search_root=/sdcard
elif [ -d /storage/emulated/0 ]; then
  search_root=/storage/emulated/0
else
  echo '找不到本地共享存储。' >&2; exit 1
fi
search_root=$(realpath "$search_root" 2>/dev/null) || {
  echo '无法访问本地共享存储。' >&2; exit 1;
}
# find -name takes a pattern; escape the characters that would change it.
pattern=$(printf '%s' "$filename" | sed 's/[][*?\\]/\\&/g') || exit 2
matches=$(find "$search_root" -maxdepth 32 -type f -size "${bytes}c" \
  -name "$pattern" 2>/dev/null | head -n 2)
count=$(printf '%s\n' "$matches" | grep -c . || true)
if [ "$count" != 1 ]; then
  echo "找不到唯一的所选镜像（匹配 $count 个）。请检查设备存储中的同名同大小文件后重试。" >&2
  printf 'matches=%s\n' "$matches" >> "$log" 2>/dev/null || true
  exit 1
fi
image=$matches
fi
tmp=$(mktemp -d "$MODDIR/.auxos.XXXXXX") || exit 1
mnt=$(mktemp -d "$MODDIR/.esp.XXXXXX") || { rm -rf "$tmp"; exit 1; }
mounted=false
cleanup() { [ "$mounted" = false ] || umount "$mnt" 2>/dev/null || true; rm -rf "$tmp" "$mnt"; }
trap cleanup EXIT
out="$tmp/AuxOsBoot.efi"
set -- generate "$image" "$template" "$out"
auxos_cmdline='loglevel=6 panic=30 qcom_scm.download_mode=mini usb_gadget_functions=adb display_no_firmware_fb'
slot_suffix=$(getprop ro.boot.slot_suffix 2>/dev/null || true)
serialno=$(getprop ro.boot.serialno 2>/dev/null || true)
[ -n "$serialno" ] || serialno=$(getprop ro.serialno 2>/dev/null || true)
if [ "$(od -An -N4 -tx1 "$image" | tr -d '[:space:]')" = 504b0304 ]; then
  live_dtb=/sys/firmware/fdt
  [ -r "$live_dtb" ] || {
    echo '无法读取当前设备的实时设备树 /sys/firmware/fdt，AuxOS 安装已取消。' >&2; exit 1;
  }
  dtb="$tmp/dtb.dtb"
  cp "$live_dtb" "$dtb" || { echo '复制当前设备树失败。' >&2; exit 1; }
  dtb_bytes=$(stat -c %s "$dtb") || exit 1
  header=$(od -An -v -tx1 -N8 "$dtb" | tr -d '[:space:]') || header=
  case "$header" in
    d00dfeed????????) ;;
    *) echo '当前设备树不是有效的 FDT，AuxOS 安装已取消。' >&2; exit 1 ;;
  esac
  dtb_total=$((0x${header#????????}))
  if [ "$dtb_total" -lt 40 ] || [ "$dtb_total" -gt 2097152 ] ||
     [ "$dtb_bytes" -ne "$dtb_total" ]; then
    echo '当前设备树大小或头部无效，AuxOS 安装已取消。' >&2; exit 1
  fi
  piano_auxos_clean_runtime_fdt "$dtb" "$tmp/dtb.strings" || {
    echo '清理当前设备树中的 Android 遗留启动字段失败。' >&2; exit 1;
  }
  auxos_cmdline=$(piano_auxos_runtime_cmdline "$auxos_cmdline" "$slot_suffix" \
    "$serialno" /proc/cmdline) || { echo '生成 AuxOS 启动参数失败。' >&2; exit 1; }
  set -- "$@" "$dtb" "$auxos_cmdline"
  printf 'dtb_source=%s dtb_bytes=%s\ncmdline=%s\n' \
    "$live_dtb" "$dtb_bytes" "$auxos_cmdline" >> "$log" 2>/dev/null || true
else
  auxos_extra=$(piano_auxos_runtime_cmdline '' "$slot_suffix" "$serialno" /proc/cmdline) || {
    echo '生成 AuxOS 启动参数失败。' >&2; exit 1;
  }
  # Leave firmware framebuffer selection to the boot image, as fastboot does.
  set -- "$@" --extra-cmdline "$auxos_extra"
  printf 'cmdline_source=image\nextra_cmdline=%s\n' "$auxos_extra" >> "$log" 2>/dev/null || true
fi
result=$("$tool" "$@") || {
  echo 'AuxOS EFI 生成失败，请检查所选 APK 或 IMG。' >&2; exit 1;
}
esp=$(piano_find_esp) || { echo '未找到 SunUEFI ESP 分区，请先创建或安装启动镜像。' >&2; exit 1; }
mount -t vfat -o rw,nosuid,nodev,uid=0,gid=0,fmask=0077,dmask=0077 \
  "$esp" "$mnt" 2>/dev/null || { echo '无法挂载 ESP 分区。' >&2; exit 1; }
mounted=true
mkdir -p "$mnt/EFI/AuxiliaryOS" || { echo '无法创建 ESP 目录。' >&2; exit 1; }
dest="$mnt/EFI/AuxiliaryOS/AuxOsBoot.efi"
cp "$out" "$dest.tmp" && cmp -s "$out" "$dest.tmp" && mv -f "$dest.tmp" "$dest" || { echo '写入 ESP 失败，请检查剩余空间。' >&2; exit 1; }
sync
umount "$mnt" || { echo '卸载 ESP 失败。' >&2; exit 1; }
mounted=false
if ! active=$("$repack" request --auxos installed --boot-device "$bootdev" --active-slot "$slot" \
    --rom-fingerprint "$rom_fingerprint" --boot-fingerprint "$boot_fingerprint" \
    --policy "$policy" --installed-state "$state" --execute 2>&1); then
  printf '%s\n' "$active" >&2
  echo 'AuxOS 文件已写入 ESP，但未切换到已安装版本；当前仍使用 BOOT 内置 AuxOS。' >&2
  exit 1
fi
printf '%s\n' "$active" >> "$log" 2>/dev/null || true
printf '%s\n' "$result"
