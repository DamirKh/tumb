# Digispark Caps Lock Keyboard

USB HID keyboard for ATtiny85/Digispark. The onboard LED (P1 by default) mirrors
the host Caps Lock indicator via the HID keyboard LED output report.

## Compile

```bash
arduino-cli compile \
  --fqbn 'ATTinyCore:avr:attinyx5:chip=85,clock=16pll' \
  --build-property compiler.path=/usr/bin/ \
  --build-property runtime.tools.ctags.path=/usr/bin \
  --build-property build.f_cpu=16500000L \
  --output-dir out .
```

`build.f_cpu=16500000L` is required: the Digispark bootloader/micronucleus and
V-USB run at 16.5 MHz.

If the board is a Digispark Model B (LED on P0 instead of P1), compile with:

```bash
--build-property compiler.cpp.extra_flags=-DLED_PIN=0
```

## Upload

Unplug the board, start the upload, then plug the board back in within the
bootloader window (~5-6 seconds):

```bash
micronucleus --run out/digispark_caps_keyboard.ino.hex
```

The board enumerates as a USB HID keyboard. Toggling Caps Lock on the host
should toggle the onboard LED.
