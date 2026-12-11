# Contributing

1. **Run the checks first.** `make -C host test` and `make -C host tsan` need
   no board and no Zephyr (Ubuntu or WSL, plus `libusb-1.0-0-dev`).
   `scripts/check-all.sh` also runs the firmware tests and the board build.
2. **Keep logic hardware-free.** Rate maths, framing, control and the
   protocol are plain C, tested on a PC. Only `acq_stm32.c`, `siggen.c` and
   `usb_scope.c` (firmware) and `transport_usb.c` (host) touch hardware.
   New logic goes in a hardware-free file with a test. Write the test first.
3. **Protocol changes are breaking.** If a frame or control request changes,
   bump `SCOPE_PROTO_VERSION` in `common/scope_proto.h`, and update both
   sides, the tests and the README's wire protocol table in the same pull
   request. `scopectl` refuses firmware with a different version.
4. **No warnings.** Firmware builds with `CONFIG_COMPILER_WARNINGS_AS_ERRORS`,
   and the host builds with `-Werror`.
5. **Watch the memory.** The STM32F103C8 has 64 KB flash and 20 KB RAM; the
   firmware uses about 81 % and 91 %. Note the new numbers (from the
   `west build` output) in any pull request that adds firmware code.
6. **Never trust input.** Validate every control request on the device and
   every frame on the host. Short, oversized or corrupt data must be counted
   and rejected, never crash.
7. **Say what was tested where.** "Tested on the simulator" and "tested on a
   board" are different claims; say which one in the pull request.
8. Commit messages: `feat: ...`, `fix: ...`, `docs: ...`, `test: ...`, `ci: ...`.
