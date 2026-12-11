# Zephyr USB Scope Logger

[![CI](https://github.com/varunramraj007-create/zephyr-usb-logger/actions/workflows/ci.yml/badge.svg)](https://github.com/varunramraj007-create/zephyr-usb-logger/actions/workflows/ci.yml)
![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)
![Zephyr](https://img.shields.io/badge/Zephyr-v4.5.0-7929d2)
![Board](https://img.shields.io/badge/board-STM32F103%20Blue%20Pill-03234B)
![Tests](https://img.shields.io/badge/tests-ASan%20%7C%20UBSan%20%7C%20TSan%20%7C%20ztest-brightgreen)

A $3 STM32 "Blue Pill" becomes a USB oscilloscope and data logger: it samples
an analog input at up to 100 kHz and streams every sample to a Linux PC, and
the PC can **prove** whether anything was lost along the way.

```
$ scopectl --rate 50000 bench --seconds 60
duration     60.00 s
frames       ... received, 0 lost in 0 gaps, 0 bad
result       PASS: nothing lost
```

> **Status:** everything except the physical board has been verified: host
> tests under ASan, UBSan and TSan, firmware logic tests (ztest on
> `native_sim`), the full firmware build for the board, and end-to-end runs
> against a simulated device. Measurements on real hardware are still to be
> filled in (see [Hardware verification](#hardware-verification)).

### The live view

`scopectl live` turns the terminal into an oscilloscope. A rising-edge
trigger keeps a periodic signal standing still, and each column shows the
min..max of its samples. This capture is a real run, **against the simulated
device** (`scopectl --sim --rate 50000 live`, a 1 kHz sine):

```
50000 Hz | 4.0 ms across | frames 207 | lost 0 | 103.3 KB/s | triggered

   ####              ####              ####              ####
  #   ##            #   ##            #   ##            #   ##
 ##    #           ##    #           ##    #           ##    #
 #      #          #      #          #      #          #      #
#       ##        #       ##        #       ##        #       ##
         #       #         #       #         #       #         #       #
          #      #          #      #          #      #          #      #
          ##    #           ##    #           ##    #           ##    #
           #   ##            #   ##            #   ##            #   ##
            ####              ####              ####              ####

3.3 V at the top, 0 V at the bottom. Ctrl+C to stop.
```

## What it shows

| Area | What is in here |
|---|---|
| RTOS | Zephyr 4.5 application: threads, mutexes, devicetree, Kconfig, a custom USB class on the new `device_next` stack |
| Bare-metal | Timer → ADC → DMA pipeline driven through STM32 LL registers, circular DMA with half/full interrupts, no CPU work per sample |
| Concurrency | Lock-free single-producer/single-consumer ring (C11 atomics) shared by the firmware ISR and the host's USB thread, stress-tested under ThreadSanitizer |
| Protocol | Versioned binary frames whose sequence numbers count lost frames exactly, so loss is measured, not guessed |
| Linux | libusb asynchronous bulk transfers, udev rule, CLI tool with CSV/binary recording and a live terminal scope |
| Testing | Hardware behind thin interfaces so the logic runs on a PC: 2,500+ host checks at 92 % line coverage, 21 ztest cases, whole sessions run against a simulated device, GitHub Actions CI |

## How it works

```mermaid
flowchart LR
    subgraph MCU["STM32F103 (Zephyr)"]
        TIM3[TIM3<br/>sample clock] -->|TRGO| ADC[ADC1<br/>PA0]
        ADC -->|DMA1 ch1<br/>circular| BUF[(sample<br/>buffer)]
        BUF -->|half/full IRQ| FR[framer<br/>ISR]
        FR --> RING[(frame ring<br/>8 x 512 B)]
        RING --> TX[USB TX thread]
        TIM1[TIM1 PWM<br/>PA8 test signal]
    end
    TX -->|bulk IN<br/>512 B frames| LIBUSB
    subgraph PC["Linux PC"]
        LIBUSB[libusb event thread<br/>8 transfers queued] --> HRING[(SPSC ring)]
        HRING --> MAIN[scopectl<br/>stats · CSV/bin · live view]
    end
    MAIN -. vendor control requests .-> MCU
```

1. **TIM3** overflows at the sample rate and triggers an **ADC1** conversion in hardware.
2. **DMA** copies each result into a circular buffer. At the half-full and
   full points it interrupts, and the ISR packs that half into 512-byte
   frames: a 16-byte header plus 248 samples.
3. A Zephyr thread keeps up to two bulk transfers in flight. If the PC falls
   behind and the ring fills, the frame is dropped **but its sequence number
   is still used**, so the PC sees the gap.
4. On the PC, a libusb thread keeps 8 transfers queued so the host controller
   always has a buffer ready, and hands frames to the main thread through a
   lock-free ring.
5. `scopectl` checks every header, counts gaps, and reports where data was
   lost: on the device (ADC overrun, ring full) or on the host.

### Wire protocol

All little-endian. Full definition: [`common/scope_proto.h`](common/scope_proto.h).

| Offset | Size | Field |
|---|---|---|
| 0 | 2 | magic `0x5343` |
| 2 | 1 | protocol version (1) |
| 3 | 1 | flags: `0x01` ADC overrun, `0x02` device dropped frames before this one |
| 4 | 4 | sequence number (counts dropped frames too) |
| 8 | 4 | index of the first sample |
| 12 | 2 | sample count (≤ 248) |
| 14 | 2 | reserved |
| 16 | 496 | samples, `uint16` (12-bit ADC codes) |

Control is done with vendor requests to the interface: `SET_RATE`, `START`,
`STOP`, `GET_STATUS` (24 bytes of counters) and `SET_SIGGEN`.

## Hardware

* STM32F103C8 "Blue Pill" (Zephyr board `stm32_min_dev`, USB on PA11/PA12)
* ST-Link V2 (or J-Link) for flashing
* One jumper wire

| Pin | Use |
|---|---|
| **PA0** | analog input, **0 to 3.3 V only** |
| **PA8** | test signal output (square wave, 20 Hz to 20 kHz) |
| PC13 | on-board LED, blinks while sampling |

To try it without a signal source, connect **PA8 to PA0** and run
`scopectl siggen 1000`.

> Many Blue Pills ship with the wrong USB pull-up resistor (R10 = 10 kΩ
> instead of 1.5 kΩ). If the PC does not see the board, check this first.

## Building

### Linux tool (any Linux, no Zephyr needed)

```sh
sudo apt install build-essential libusb-1.0-0-dev
make -C host            # builds host/build/scopectl
make -C host test       # tests under AddressSanitizer + UBSan
make -C host tsan       # threaded tests under ThreadSanitizer
host/build/scopectl --sim live    # try it with the simulated device
```

Allow your user to open the device without sudo:

```sh
sudo cp host/udev/99-scopectl.rules /etc/udev/rules.d/
sudo udevadm control --reload       # then replug the board
```

On Windows, run it in WSL and pass the board through with usbipd-win; the
steps are in [the hardware checklist](docs/HARDWARE_CHECKLIST.md#setup-on-a-windows-pc-wsl).

### Firmware

Set up the [Zephyr SDK](https://docs.zephyrproject.org/latest/develop/getting_started/index.html),
then use this repository as the workspace manifest. It fetches only the STM32
modules:

```sh
mkdir zephyr-ws && cd zephyr-ws
git clone https://github.com/varunramraj007-create/zephyr-usb-logger.git
west init -l zephyr-usb-logger && west update --narrow -o=--depth=1
west build -b stm32_min_dev zephyr-usb-logger/firmware
west flash              # OpenOCD + ST-Link; or: west flash -r jlink
```

`scripts/check-all.sh` runs every check CI runs.

## Using it

```sh
scopectl status                                   # state and counters
scopectl siggen 1000                              # 1 kHz on PA8 (0 = off)
scopectl --rate 50000 live                        # terminal oscilloscope
scopectl --rate 20000 record --seconds 10 --out run.csv
scopectl --rate 100000 record --out run.bin       # raw frames, until Ctrl+C
scopectl --rate 50000 bench --seconds 60          # exit 0 only if nothing was lost
```

CSV columns: `sample_index,time_s,adc_code,volts`. Lost frames appear as
jumps in `sample_index`. `.bin` files are the raw frames back to back.

Exit codes: 0 OK, 1 error, 2 bench detected loss, 64 bad arguments, 69 no device.

## Design decisions

* **Direct LL registers instead of Zephyr's ADC/DMA drivers.** The Zephyr ADC
  API is built around single reads and software-timed sequences. A hardware
  timer trigger with circular DMA needs no CPU per sample, which is what makes
  100 kHz on a 72 MHz part realistic. The register code sits in one file
  (`acq_stm32.c`) behind a small interface.
* **Sequence numbers count dropped frames.** Dropping a frame still uses its
  number, so the PC knows exactly how many frames were lost and where, without
  any extra messages.
* **Logic separated from hardware.** Rate calculation, framing, control and
  the protocol are plain C with no hardware access, so they are tested on a
  PC. Only `acq_stm32.c`, `siggen.c` and `usb_scope.c` touch hardware.
* **No shell on the device.** The Zephyr shell would not fit in 64 KB of
  flash next to the USB stack (it overflowed by about 13.7 KB), so all control
  goes through vendor requests.

The full design (timing and bandwidth budgets at 100 kHz, which thread owns
what, the loss accounting, and the alternatives that were turned down) is in
[`docs/DESIGN.md`](docs/DESIGN.md).

## Testing

| What | Where it runs | Command |
|---|---|---|
| Protocol, ring, stats, writer, live view, CLI | PC, AddressSanitizer + UBSan | `make -C host test` |
| Whole `record` / `bench` / `live` runs against the simulated device | PC, ASan + UBSan, and ThreadSanitizer | `make -C host test tsan` |
| Device and PC threads sharing the lock-free rings | PC, ThreadSanitizer | `make -C host tsan` |
| Rate maths, framing, control logic (firmware) | `native_sim`, ztest | `west twister -T firmware/tests -p native_sim/native/64` |
| Firmware for the board, warnings as errors | cross-compiled | `west build -b stm32_min_dev firmware` |
| Line coverage of the host and shared code | PC, gcovr | `make -C host coverage` |
| Registers, USB on the wire, analog accuracy | **the board only** | [`docs/HARDWARE_CHECKLIST.md`](docs/HARDWARE_CHECKLIST.md) |

Coverage is 92 % of lines and 95 % of functions over `common/` and
`host/src/`. `main.c` and `transport_usb.c` need a real device and are not
counted. CI runs all of these except the board checks on every push.

Testing found real bugs before any hardware existed: a hang when stopping a
USB stream (the cancel could slip between a callback's check and its
resubmit), a data race in the simulator, and a simulator frame cut off by
STOP being miscounted as a drop. The two simulator bugs now have tests (the
race under ThreadSanitizer). The USB fix moves all cancelling onto the libusb
event thread, so the race can no longer happen; like the rest of
`transport_usb.c`, it can only be exercised on a real board.

## Measured results

To be filled in after testing on the board:

| Measurement | Result |
|---|---|
| Highest rate with zero loss over 60 s | _TBD_ |
| USB throughput at that rate | _TBD_ |
| ADC reading of 0 V / 1.65 V / 3.3 V inputs | _TBD_ |
| Firmware size | 52.8 KB flash (80.6 %), 18.6 KB RAM (91.0 %) |

## Hardware verification

The checklist for the first run on a real board is in
[`docs/HARDWARE_CHECKLIST.md`](docs/HARDWARE_CHECKLIST.md).

## Project layout

```
common/      protocol and lock-free ring, shared by firmware and host
firmware/    Zephyr application, board overlay, ztest unit tests
host/        scopectl: libusb transport, simulator, writer, live view, tests
docs/        DESIGN.md (how it works, budgets) and HARDWARE_CHECKLIST.md
scripts/     check-all.sh (every CI check, locally)
west.yml     Zephyr workspace manifest (v4.5.0, STM32 modules only)
```

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md): tests first, logic kept
hardware-free, and protocol changes bump the version on both sides.

## License

MIT, see [LICENSE](LICENSE). USB ID 1209:0001 is the [pid.codes](https://pid.codes)
test ID; use your own ID before distributing hardware.
