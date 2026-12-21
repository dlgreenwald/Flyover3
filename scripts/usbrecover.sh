#!/usr/bin/env bash
# usbrecover.sh — re-enumerate a wedged USB device without a host reboot.
#
# No args: resets the Adafruit (239a) device (the MatrixPortal).
#   sudo ./usbrecover.sh
# "all": resets the whole xHCI controller instead — drops every USB device
#   (keyboard/mouse included); run from a session you can recover.
#   sudo ./usbrecover.sh all
#
# Run with sudo. Safe to re-run.
set -u

DRIVER=/sys/bus/usb/drivers/usb

device_name() {
    # the sysfs name (e.g. "3-2") of the Adafruit device. The raw
    # device-path scan is the reliable finder (CDC data interfaces bind
    # to cdc_acm, so the usb-driver dir often has no entry)
    for p in /sys/bus/usb/devices/*-*; do
        case "$(basename "$p")" in *:*) continue ;; esac
        [ "$(cat "$p/idVendor" 2>/dev/null)" = "239a" ] \
            && { basename "$p"; return 0; }
    done
    for ifc in $(ls "$DRIVER" | grep ':'); do
        d=${ifc%%:*}
        [ "$(cat "$DRIVER/$ifc/../../../idVendor" 2>/dev/null)" = "239a" ] \
            && { echo "$d"; return 0; }
    done
    return 1
}

rebind() {
    local name="$1"
    echo "unbinding $name ..."
    echo -n "$name" > "$DRIVER/unbind"
    sleep 2
    echo "binding $name ..."
    echo -n "$name" > "$DRIVER/bind"
    sleep 1
}

if [ "$(id -u)" -ne 0 ]; then
    echo "run with sudo:  sudo $0 [all]" >&2
    exit 1
fi

if [ "${1:-}" = "all" ]; then
    for h in /sys/bus/usb/drivers/xhci_hcd/*; do
        case "$(basename "$h")" in *:*|uevent|bind|unbind) continue ;; esac
        echo "resetting controller $(basename "$h") ..."
        echo -n "$(basename "$h")" > /sys/bus/usb/drivers/xhci_hcd/unbind
        sleep 3
        echo -n "$(basename "$h")" > /sys/bus/usb/drivers/xhci_hcd/bind
    done
    echo "controller reset done — USB devices will re-enumerate"
    exit 0
fi

name=$(device_name) || {
    echo "no Adafruit (239a) device found on the bus — is it plugged in?"
    exit 1
}
echo "found Adafruit device: $name"
rebind "$name"
echo "done — re-check with:  lsusb | grep 239a && ls /dev/ttyACM*"
