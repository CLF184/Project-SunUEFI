#!/system/bin/sh
# Uninstallation may restore only an intact wrapper belonging to this exact current ROM.
MODPATH=${0%/*}
ui_print() { echo "$*"; }
. "$MODPATH/common.sh"
esp=/mnt/vendor/sunuefi_esp
mounted=false
esp_device=$(piano_find_esp 2>/dev/null || true)
mkdir -p "$esp"
if ! grep -q " $esp " /proc/mounts; then
  if mount -t vfat -o rw,nosuid,nodev,uid=0,gid=0,fmask=0077,dmask=0077,context=u:object_r:system_file:s0 \
      "$esp_device" "$esp" 2>/dev/null; then
    mounted=true
  fi
fi
if grep -q " $esp " /proc/mounts; then
  rm -f "$esp/sunuefi/storage/grow.pending" \
    "$esp/sunuefi/storage/grow.attempt" \
    "$esp/sunuefi/storage/grow.log" \
    "$esp/sunuefi/storage/piano-resize-f2fs" \
    "$esp/sunuefi/storage/fsck.f2fs" \
    "$esp/sunuefi/storage/resize.f2fs"
  rmdir "$esp/sunuefi/storage" "$esp/sunuefi" 2>/dev/null || true
fi
[ "$mounted" != true ] || umount "$esp" 2>/dev/null || true
rm -f /metadata/sunuefi/storage-early.rc
rmdir /metadata/sunuefi 2>/dev/null || true
if [ -f "$MODPATH/installed-core.json" ]; then
  echo "已移除引导助手，BOOT 保持原样。"
  exit 0
fi
[ -f "$MODPATH/module-policy.sh" ] && [ -f "$MODPATH/install-state.json" ] || {
  echo "SunUEFI: no installation state; BOOT was not changed by this uninstall."; exit 0;
}
. "$MODPATH/module-policy.sh"
piano_check_payload && piano_current_identity || exit 1
"$MODPATH/bin/piano-boot-repack" restore --boot-device "$bootdev" --active-slot "$slot" \
  --rom-fingerprint "$rom_fingerprint" --boot-fingerprint "$boot_fingerprint" \
  --installed-state "$MODPATH/install-state.json" --policy "$MODPATH/policy.json" --require-ready --execute || {
  echo "SunUEFI: restore refused. No old-ROM image may be written over an OTA BOOT."; exit 1;
}
