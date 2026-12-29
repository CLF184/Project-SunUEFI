#!/system/bin/sh
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Convert a user-selected AuxOS APK or AuxOS boot image into the ESP AuxOsBoot.efi. The WebUI
# supplies only the selected file name as UTF-8 hex and its byte length.
set -eu
MODDIR=${0%/*}
. "$MODDIR/common.sh"
name_hex=${1:-}
bytes=${2:-}
case "$name_hex" in ''|*[!0-9a-f]*) echo '所选文件名无效。' >&2; exit 2 ;; esac
case "$bytes" in ''|*[!0-9]*) echo '所选镜像容量无效。' >&2; exit 2 ;; esac
[ "${#name_hex}" -le 510 ] || { echo '所选文件名过长。' >&2; exit 2; }
[ "$(id -u)" = 0 ] || { echo '需要 Root 权限。' >&2; exit 1; }
[ "$(getprop ro.product.device)" = piano ] || { echo '此工具只支持小米平板 8 Pro。' >&2; exit 1; }
tool="$MODDIR/bin/piano-auxos-efi"
template="$MODDIR/auxos/AuxOsBootTemplate.efi"
[ -x "$tool" ] || { echo 'AuxOS 转换组件未安装，请更新模块。' >&2; exit 1; }
[ -f "$template" ] || { echo 'AuxOS 模板缺失，请更新模块。' >&2; exit 1; }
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
tmp=$(mktemp -d "$MODDIR/.auxos.XXXXXX") || exit 1
mnt=$(mktemp -d "$MODDIR/.esp.XXXXXX") || { rm -rf "$tmp"; exit 1; }
mounted=false
cleanup() { [ "$mounted" = false ] || umount "$mnt" 2>/dev/null || true; rm -rf "$tmp" "$mnt"; }
trap cleanup EXIT
out="$tmp/AuxOsBoot.efi"
result=$("$tool" generate "$image" "$template" "$out") || {
  echo 'AuxOS EFI 生成失败，请确认文件是 AuxOS APK 或 Android boot v0 镜像。' >&2; exit 1;
}
esp=$(piano_find_esp) || { echo '未找到 SunUEFI ESP 分区，请先创建或安装启动镜像。' >&2; exit 1; }
mount -t vfat -o rw,nosuid,nodev,uid=0,gid=0,fmask=0077,dmask=0077 \
  "$esp" "$mnt" 2>/dev/null || { echo '无法挂载 ESP 分区。' >&2; exit 1; }
mounted=true
mkdir -p "$mnt/EFI/AuxiliaryOS" || { echo '无法创建 ESP 目录。' >&2; exit 1; }
cp "$out" "$mnt/EFI/AuxiliaryOS/AuxOsBoot.efi" || { echo '写入 ESP 失败，请检查剩余空间。' >&2; exit 1; }
sync
umount "$mnt" || { echo '卸载 ESP 失败。' >&2; exit 1; }
mounted=false
printf '%s\n' "$result"
