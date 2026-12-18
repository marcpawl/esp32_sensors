# Test cases

All cases live in `libsimulatortestcases`, a host-only WHOLE_ARCHIVE component
linked by `unit-tests-linux`. It requires `libsimulator`, so the chip driver
must never add `components/simulator/tests` to its component search path.

Add a case to the matching source and list it in `CMakeLists.txt`. The cases
use the software GPIO model and the shared logic pin map; they cover the
one-switch console protocol (`power` and `switch_config`) and hardware
stores. Switch state is never stored in NVS: `scripts/donny.py` preserves
`power` and `switch_config` across a simulator restart and re-applies them
on launch.

Run the cases through `unit-tests/unit-tests-linux`.
