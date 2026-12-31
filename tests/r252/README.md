# R252 CPU-only host tests

Use the repository root and a separate source tree with the Bionic patches applied through R252. The host tests issue no graphics commands and do not need an Android binary. The Linux queue test uses logical CPUs 0 and 1.

```sh
out=$(mktemp -d)
bash tests/r252/host.sh "$patched_tree" "$out"
for d in 807b 9cd2; do
    python3 tests/r252/windows.py "$private/$d/logs/android-game.log" > "$out/$d.in"
    "$out/bench" "$private/$d/layouts" < "$out/$d.in" > "$out/$d.run"
done
python3 tests/r252/drains.py "$private/807b/logs/android-game.log" > "$out/drains"
"$out/queue" < "$out/drains" > "$out/wait"
python3 tests/r252/report.py "$out"
```

Layouts use the private scalar output of tests/r208/layouts.py. Each low-FPS window without compilation supplies the draw count and differences between the nearest cumulative GOW61 reports. The layout sampling weights target the observed mean writes per draw. Partial updates approximate layout reuse. Conditional change probability targets the omitted fraction. Actual binding order and payloads are unknown. The benchmark times both materialization and packing on the calling thread using CLOCK_THREAD_CPUTIME_ID, five seeds and eleven measured pairs per seed. Each timed arm repeats six frames. The CPU results cover eligible layouts only. They exclude resource resolution, synchronization, handoff to the driver and rendering. The host check exercises the direct code from the overlay with a command sink, including bit 63 and allocation failure.

The queue experiment measures only the producer thread. It uses the logged release frequency divided by FPS and an approximate mean wait inferred from the release fraction. The consumer receives a synthetic deadline and one or 48 one-KiB packets. The original residual spin budget alternates between 6 and 18 microseconds. Actual queue depths and the fraction of earlier prefix probes are unknown. Compare 21 paired trials after warm-up. The consumer verifies packet order and completion. Time asleep saves CPU but does not imply an earlier frame. Never sum the two tests.

The overlay accepts GOW252_LEGACY_RELEASE and GOW252_LEGACY_WRITES to disable each experiment independently. It does not alter shaders, geometry or page permissions.
