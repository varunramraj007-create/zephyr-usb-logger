# Hardware verification checklist

Everything in this project was checked on a PC (unit tests, sanitizers,
ztest on `native_sim`, the firmware build, a simulated device). The items
below can only be checked on a real Blue Pill. Work through them in order,
because each step depends on the one before it. Record results in the
README's "Measured results" table.

Back to the [README](../README.md).

## Setup on a Windows PC (WSL)

`scopectl` is a Linux program. On Windows it runs inside WSL, and WSL only
sees a USB device after it has been handed over with
[usbipd-win](https://github.com/dorssel/usbipd-win). One-time setup, in
PowerShell **as administrator**:

```powershell
winget install usbipd
```

**Flashing, easiest from Windows:** download `firmware-stm32_min_dev` from
the latest successful run on the repository's Actions tab (or build it with
`west build`). Then write `zephyr.bin` at address `0x08000000` with
STM32CubeProgrammer over the ST-Link.

**Every time the Blue Pill is plugged in**, hand it to WSL (the board's
own USB port, not the ST-Link):

```powershell
usbipd list                          # find the BUSID of 1209:0001
usbipd bind --busid <BUSID>          # once per device, as administrator
usbipd attach --wsl --busid <BUSID>  # after every replug
```

Then, in WSL:

```sh
lsusb | grep 1209:0001               # the board is visible
sudo cp host/udev/99-scopectl.rules /etc/udev/rules.d/
sudo udevadm control --reload        # then detach + attach again
host/build/scopectl status
```

To flash from WSL with `west flash` instead, attach the ST-Link the same
way. OpenOCD may then need `sudo` or the ST-Link udev rules.

## 0. Before powering up

- [ ] Chip marking: `STM32F103C8` (64 KB) or `C8` that is really 128 KB.
      Clones (CKS32, GD32, APM32) may differ in ADC timing and USB behaviour;
      write down which one you have.
- [ ] USB pull-up R10 on D+ (PA12) measures **1.5 kΩ**. Many boards have
      10 kΩ, which can stop enumeration on some PCs.
- [ ] BOOT0 jumper at 0.

## 1. Flash

- [ ] ST-Link wired: SWDIO, SWCLK, GND, 3.3 V.
- [ ] `west flash` succeeds (OpenOCD). If the chip is read-protected or a
      clone ID is rejected, try `west flash -r jlink` or STM32CubeProgrammer.
- [ ] Console on USART1 (PA9 TX, 115200 baud) prints the startup line with
      rate 20000 Hz and siggen 1000 Hz, and no errors.

## 2. USB enumeration

- [ ] `lsusb` shows `1209:0001` "USB Scope Logger".
- [ ] `lsusb -v -d 1209:0001`: one vendor-class interface (0xFF), one bulk IN
      endpoint with 64-byte max packet, serial number not empty, 100 mA.
- [ ] udev rule installed: `scopectl status` works without sudo.
- [ ] `dmesg` shows no errors or resets.
- [ ] Unplug and replug 5 times: it enumerates every time.

## 3. Control requests

- [ ] `scopectl status`: idle, 20000 Hz, protocol v1, 248 samples per frame.
- [ ] `scopectl --rate 12345 start`, then `status`: sampling, and the reported
      rate is the closest reachable rate (it may differ slightly from 12345).
- [ ] `scopectl stop`: idle. The LED on PC13 blinks only while sampling.
- [ ] `scopectl siggen 0`, then `siggen 20000`: no error. `siggen 5` is
      refused by the tool.

## 4. Test signal (PA8)

- [ ] Oscilloscope or logic analyser on PA8: `siggen 1000` gives a 1.000 kHz
      square wave at 50 % duty and 0 to 3.3 V.
- [ ] Check 20 Hz and 20 kHz too (TIM1 prescaler 71 means a 1 MHz timer
      clock, so 20 kHz is exactly 50 counts).

## 5. ADC accuracy (PA0)

Never put more than 3.3 V or less than 0 V on PA0.

- [ ] PA0 to GND: `record --seconds 1 --out gnd.csv`, mean code close to 0
      (expect under ~20).
- [ ] PA0 to 3.3 V: mean close to 4095.
- [ ] PA0 to a divider at about 1.65 V (two equal resistors): mean close to
      2048. Compare against a multimeter and note the error in mV.
- [ ] Note the noise (max minus min code) at each point.

## 6. Streaming and timing

- [ ] Wire **PA8 to PA0**, `siggen 1000`, `scopectl --rate 50000 live`:
      the square wave stands still ("triggered"), one period is 50 samples.
- [ ] Sample rate accuracy: record 10 s at 20 kHz with a 1 kHz signal and
      count edges in the CSV. 10,000 rising edges means the timer and the
      sample clock agree.
- [ ] `bench --seconds 60` at 20, 50, 80 and 100 kHz. Note the highest rate
      that gives `PASS: nothing lost`, and the KB/s.
- [ ] At a rate that fails, the summary says **where** the loss happened
      (device dropped, ADC overruns, or host). Check that it makes sense.
- [ ] `status` after a run: `frames_sent` matches the frames the host
      received.

## 7. Robustness

- [ ] Ctrl+C during `live` and `record`: the tool exits cleanly, the cursor
      comes back, the CSV is complete, and the device is idle afterwards.
- [ ] Unplug during `record`: the tool reports "device unplugged" and exits
      with an error, without hanging.
- [ ] Start `record` twice at once: the second one reports that the
      interface is busy.
- [ ] Leave `record` running at 20 kHz for 1 hour: no gaps, no USB resets.

## 8. Resources (optional)

- [ ] Flash and RAM use match the build output (52.8 KB / 18.6 KB).
- [ ] If the device misbehaves at high rates, enable the thread analyzer in
      a debug build and check the stack headroom of the USB TX thread
      (1024 bytes) and main (1024 bytes).
- [ ] If a `record` ever stops receiving frames while `status` (run from a
      second terminal) still says "sampling", a DMA transfer error may have
      halted the channel (see the note in `firmware/src/acq_stm32.c`).
      Expected: never happens.
