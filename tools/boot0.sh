#!/usr/bin/env bash
# Reboot the KagigataDisk into its UF2 bootloader, whichever firmware runs:
#   example/001 (USB drive): delete command/update-firmware on the drive and
#     flush, which the firmware takes as the request (it reboots 1 s later).
#     The drive is found by USB VID:PID and mounted through udisks if nothing
#     has mounted it yet.
#   example/002, 004 (FIDO2 key): the KG_BOOTSEL vendor command (tools/kgfido.py).
#     The key erases its credentials first, after a finger is held on its
#     card contacts for 3 s (all LEDs lit).
#   example/003 (touch sensor): the KT_BOOTSEL command, sent straight to its
#     hidraw node; no touch needed (the GUI's "Flash other firmware" does the same).
#   ./tools/boot0.sh
set -euo pipefail
source "$(dirname "$0")/env.sh"

VID="$KAGIGATA_VID"
PID="$KAGIGATA_PID"

if dev="$(find_disk "$VID" "$PID")"; then
  mnt="$(mount_disk "$dev")" ||
    { echo "could not mount $dev (run tools/install.sh?)" >&2; exit 1; }

  rm -f "$mnt/command/update-firmware"
  sync
  # The board reboots 1 s after the deletion lands; unmount before it vanishes.
  udisksctl unmount -b "$dev" --no-user-interaction >/dev/null 2>&1 || true
  echo "deleted command/update-firmware on $dev ($mnt)"
elif hid="$(find_hidraw "$KGFIDO_VID" "$KGFIDO_PID")"; then
  python3 "$WS_ROOT/tools/kgfido.py" --device "$hid" bootsel
elif hid="$(find_hidraw "$KGTOUCH_VID" "$KGTOUCH_PID")"; then
  # One 64-byte output report: command 0x7F (KT_CMD_BOOTSEL), zero padded.
  printf '\x7f' | dd of="$hid" bs=64 count=1 conv=sync status=none
  echo "sent KT_CMD_BOOTSEL to $hid"
else
  echo "no $VID:$PID drive, no $KGFIDO_VID:$KGFIDO_PID FIDO key and no $KGTOUCH_VID:$KGTOUCH_PID touch sensor found" >&2
  exit 1
fi
