## What this changes

## How it was tested
- [ ] `make -C host test` and `make -C host tsan` pass
- [ ] Firmware tests pass (`west twister -T firmware/tests -p native_sim/native/64`)
- [ ] `west build -b stm32_min_dev firmware` has no warnings (flash / RAM used: )
- [ ] Tried with the simulator (`scopectl --sim ...`)
- [ ] Tried on a real Blue Pill (which checklist steps):

## Protocol or docs
- [ ] No frame or control request change, **or** `SCOPE_PROTO_VERSION` bumped and both sides updated
- [ ] README still matches the code (commands, pins, protocol table)
