# Design

How the logger works inside, and the numbers behind each choice. Back to the
[README](../README.md).

## Goals

1. Sample one analog input at a steady rate from 100 Hz to 100 kHz.
2. Never lose a sample silently: every loss is counted, and the report
   says where it happened (ADC, device buffer, or PC).
3. Fit in an STM32F103C8: 72 MHz Cortex-M3, 64 KB flash, 20 KB RAM,
   full-speed USB.
4. Test everything except the register code without hardware.

## Budgets at 100 kHz

| Quantity | Value | Why it is fine |
|---|---|---|
| ADC conversion | 41 cycles at 12 MHz = 3.4 µs | the sample period is 10 µs |
| DMA interrupts | 1 every 2.48 ms (each half of a 496-sample buffer) | about 400 per second |
| Frames | 100,000 / 248 = 403 per second | |
| USB payload | 403 × 512 B = 206 KB/s | full-speed bulk tops out near 1 MB/s in practice |
| USB packets | 403 × 8 = 3.2 per 1 ms USB frame | up to 19 bulk packets fit in one |
| Device buffer | 8 frames = 1,984 samples = 19.8 ms | covers a PC that is late by up to ~20 ms |
| PC buffer | 1,024 frames = 2.5 s | covers a busy PC or a slow disk |

The device buffer is the tight one. RAM is 91 % used, so the frame ring
cannot simply grow. The PC side keeps 8 transfers queued, so the USB host
controller always has somewhere to put the next frame without waiting for
`scopectl`.

## Data path

```
TIM3 update ─TRGO─▶ ADC1 ─▶ DMA1 ch1 ─▶ dma_buf[496]   (no CPU per sample)
                                          │ half / full interrupt
                                          ▼
                       framer_push_block() in the ISR: header + 248 samples
                                          │ lock-free ring, 8 x 512 B
                                          ▼
                       tx_thread: up to 2 bulk IN transfers in flight
                                          │ USB full speed
                                          ▼
     libusb event thread: 8 transfers queued ─▶ SPSC ring (1,024 frames)
                                          │
                                          ▼
     main thread: decode, check seq, stats ─▶ CSV / .bin / live view
```

### Threads and who owns what

| Side | Context | Owns |
|---|---|---|
| Device | DMA ISR (priority 0) | framer producer side, seq and sample index |
| Device | `tx_thread` (priority 2) | framer consumer side, in-flight count |
| Device | USB stack thread | control requests, transfer completions |
| Device | `main` | LED only, after setup |
| PC | libusb event thread | transfers, ring producer side |
| PC | main thread | ring consumer side, stats, output |

Each ring has exactly one producer and one consumer, so it needs only C11
acquire/release atomics, no locks. One lock is needed: a mutex on the
device's consumer side, because STOP (from the USB stack thread) flushes the
ring while `tx_thread` may be reading it.

## Loss accounting

Every frame's header carries a sequence number. The rule that makes the
accounting exact: **a dropped frame still uses its sequence number.**

| Where it is lost | How it is seen |
|---|---|
| ADC (the DMA ISR ran too late, both halves done) | `ADC_OVERRUN` flag on the next frame, `adc_overruns` counter |
| Device ring full (the PC is not reading) | gap in seq, `DEV_DROPPED` flag, `frames_dropped` counter |
| PC ring full (`scopectl` too slow) | gap in seq, `ring_full_rejects` counter |
| Corrupt or short transfer | `bad_frames` counter, frame discarded |

`bench` passes only if every one of these is zero. A frame cut short by
STOP is discarded and not counted as a loss, on the device and in the
simulator alike.

## Control

Vendor requests on interface 0, data little-endian:

| Request | Direction | Data | Notes |
|---|---|---|---|
| `SET_RATE` 0x01 | OUT | u32 Hz | refused while sampling; the actual rate is in `GET_STATUS` |
| `START` 0x02 | OUT | none | stop → flush → reset seq → start |
| `STOP` 0x03 | OUT | none | |
| `GET_STATUS` 0x04 | IN | 24 bytes | state, version, rate, counters, test signal |
| `SET_SIGGEN` 0x05 | OUT | u32 Hz | 0 = off, 20..20,000 Hz |

Unknown requests and wrong lengths are stalled.

## Choices and alternatives

| Choice | Alternative | Why |
|---|---|---|
| STM32 LL registers for timer/ADC/DMA | Zephyr ADC + DMA APIs | the Zephyr ADC API is built around single reads; a hardware trigger with circular DMA needs no CPU per sample |
| Custom vendor class | USB CDC (virtual serial port) | CDC adds a serial-port layer for no gain; bulk transfers carry fixed binary frames directly |
| Fixed 512-byte frames | Variable-length packets | every frame decodes the same way, and the header is checked against a known size |
| Sequence numbers that include drops | Acknowledgements and retries | the device cannot store retries in 20 KB; exact counting is what a logger needs |
| libusb async API, 8 transfers | synchronous `libusb_bulk_transfer` | a synchronous loop leaves the bus idle between calls |
| No shell on the device | Zephyr shell over CDC | it overflowed flash by about 13.7 KB |
| Simulated device in the host code | testing only on hardware | every host path, including whole sessions, runs in CI |

## Known limits

- **Rate accuracy** depends on the HSE crystal. The reachable rate is
  72 MHz / (prescaler × period), and `GET_STATUS` reports the actual value.
- **One channel.** More channels would split the same bandwidth and need a
  scan-mode DMA layout and a protocol version bump.
- **A late ISR beyond one buffer (~5 ms at 100 kHz)** is not detected, only a
  late ISR within one buffer. Nothing in the firmware locks interrupts that
  long. See the note in `acq_stm32.c`.
- **A DMA transfer error** stops sampling until the next START. It needs a
  bad DMA address, and both addresses are fixed.
- **Input range** is 0 to 3.3 V with no protection; see the README.
