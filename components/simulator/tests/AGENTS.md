# Test cases

All cases live in `libsimulatortestcases`, a host-only WHOLE_ARCHIVE component
linked by `unit-tests-linux`. It requires `libsimulator`, so the chip driver
must never add `components/simulator/tests` to its component search path.

Add a case to the matching source and list it in `CMakeLists.txt`. The cases
use `Nvs`, the software GPIO model, and the shared logic pin map; they cover
the console protocol and the switch-restore path.

Run the cases through `unit-tests/unit-tests-linux`.
