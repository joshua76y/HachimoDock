# ESP32-P4 v3 RAM-only power probe

This temporary diagnostic prints a UART heartbeat and toggles the Waveshare
4.3-inch board's GPIO26 backlight output. It does not initialize the display, network, filesystem,
NVS, OTA or flash, and it contains no production application logic. It is
intended to distinguish a failure that also occurs in a minimal program from
one that depends on the normal runtime; it does not measure supply rails.

Build with ESP-IDF 5.5.4 for ESP32-P4 revision 3 and inspect the resulting
image with `esptool --chip esp32p4 image-info`: every loadable segment must be
in internal/TCM/RTC RAM, with no mapped flash sections. The build must retain
`CONFIG_APP_BUILD_TYPE_RAM=y` and `CONFIG_APP_BUILD_TYPE_PURE_RAM_APP=y`.

Use the documented `esptool --no-stub load-ram` command only; **never flash
this image**. Entering the ROM loader interrupts the running application.
The prior flash image and its data are not changed; a hardware reset or power
cycle starts the previously installed application again. The backlight may not
be visibly blinking without display initialization; do not infer that the probe
is running from a blank screen. Confirm the UART heartbeat immediately before
disconnecting power. After disconnection, a return to the installed application
is evidence of a reset only when that running state was confirmed first.

ESP-IDF 5.5.4's pure-RAM image places some startup tables after `_heap_start`
on this target. The probe reserves `_heap_start` through `0x4ff60000` to keep
the heap from overwriting those tables; recheck the link map if the image or
toolchain changes. This reservation is only for the diagnostic, not the normal
firmware. The probe was confirmed to reach `app_main` and emit continuous UART
heartbeats before the 2026-12-03 unplug test.
