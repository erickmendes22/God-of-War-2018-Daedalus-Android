# R249 host comparisons

Use Linux x86-64, Python 3, Git with baseline 577b34e and GCC 14 or later.
Keep captures and generated data outside Git. Run from the project root.

```sh
tmp=$(mktemp -d)
python3 tests/r249/replay.py "$tmp"
"$tmp/stream"
g++ -std=c++20 -O3 -pthread -Igpu/shadps4 tests/r249/locks.cpp gpu/shadps4/common/spin_lock.cpp -o "$tmp/locks"
for n in 1 2 3; do "$tmp/locks" /path/to/protect "$n"; done
taskset -c 2 "$tmp/draw" /path/to/layouts /path/to/heavy
```

Use the two game logs separately. For each frame report below 30 FPS with zero
compiles, put the reported draws/frame in heavy, one integer per line. For the
corresponding preceding stall records with no compiles, put the protection call
count and page count on each line of protect. Use tests/r208/layouts.py without
an inventory argument for layouts. Where WADs are absent, supply a stage index
derived from the known numeric banks (one row per unambiguous ID in the form
S decimal_ID kind 0 fingerprint). This checks the ID and stage kind only.
Use only trusted local fixture data.

* stream extracts both versions of the actual ring functions. The scheduler
  advances synthetically. Check alignment, overlap, waiting and rollback.
  Fit the original ring peak in a single pending burst, then replay identical
  sizes. Modes 0, 1 and 2 use full blocks, uniform 1–12 MiB and powers of two
  from 128 KiB to 16 MiB. Report capacity over 100 seeds, excluding driver,
  dedicated and guest allocations. Queries count calls to the mock IsFree.
* locks uses actual mprotect on a private 4 MiB range, distributing each
  record's pages across calls and alternating permissions. All workers share
  a lock. The output columns are elapsed before/after and aggregate CPU
  before/after in ms per modeled record. Two warmups, 16 alternating pairs.
  Concurrency, mapping topology and fault timing were not captured.
* draw compares scalar state and packet payloads with the baseline for all
  supplied layouts. Each row contains draws, repetition length (1/4/16),
  CPU milliseconds per synthetic frame before and after. Two warmups and
  17 paired runs of eight frames per window. One scalar bind per draw with
  randomized payload changes. No Vulkan submission, shader or device timing.
* Report medians of paired differences separately. Do not sum CPU and wall
  time savings or extrapolate them to Android frame rates.
