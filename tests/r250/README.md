# Local CPU tests

Run from the repository root on x86-64 Linux with GCC and Python 3.

```sh
g++ -std=c++20 -O3 -pthread -Igpu/shadps4 tests/r250/contention.cpp -o /tmp/contention250
timeout 30 /tmp/contention250
g++ -std=c++20 -O3 -pthread -Igpu/shadps4 tests/r250/locks.cpp gpu/shadps4/common/spin_lock.cpp -o /tmp/locks250
for n in 1 2 3; do timeout 90 /tmp/locks250 "$samples" "$n"; done
echo '1923 6656' | python3 tests/r250/lookup.py
python3 tests/r250/inventory.py "$pipeline_directory"
```

Use a private text file for samples, one pair of protect calls and total pages
per stall, separated by a space. The replay used zero-compile stalls inside
zero-compile windows below 30 FPS. Each replay distributes the pages across
calls and alternates read-only and writable protection at one shared base.
Thread scheduling, addresses, permission order and contention are synthetic.
The columns give elapsed milliseconds for R249 and R250 followed by total CPU
milliseconds for each, normalized by sample count. Compare paired differences.

Lookup uses the R131 host fixture with synthetic descriptors and two VS
variants. Each line gives lookups per frame, repetition length, R249 CPU ms
and R250 CPU ms. The longest repetition means stable bindings. The inventory
only estimates potential coverage from distinct minimum SPIR-V bindings.
Neither the key distribution nor the switching rate represents a draw trace.
Do not add these benchmark times together or convert them to device FPS.
