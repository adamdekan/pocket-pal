#!/bin/sh
# esp-emu with the test's own name server, so that pool.ntp.org is this machine.
# Everything else goes through unchanged. kode-emu runs it by $KODE_EMU_ESP_EMU.
for a in "$@"; do
    shift
    case "$a" in user,net=*) a="$a,dns=${PAL_E2E_DNS:-127.0.0.1}" ;; esac
    set -- "$@" "$a"
done
exec "${PAL_ESP_EMU:?the real esp-emu}" "$@"
