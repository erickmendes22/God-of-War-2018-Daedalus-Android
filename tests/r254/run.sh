set -eu
g++ -std=c++20 -O3 -I. bench.cpp -l:libxxhash.so.0 -o bench
./bench <counts.txt >timings.txt 2>stats.txt
