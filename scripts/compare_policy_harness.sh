# compares cachelet against libCacheSim, which also implements a policy harness
# usage: scripts/compare_policy_harness.sh <policy> [sizes...]
#        scripts/compare_policy_harness.sh mrc <keys-file> <trace-name>   (miss-ratio curves, all policies)
# example: scripts/compare_policy_harness.sh mrc traces/prod/msr_hm_0_keys.txt msr_hm_0
set -euo pipefail

LIBCACHESIM_DIR="${LIBCACHESIM_DIR:-../libCacheSim}"   # override with an env var
TRACE_CSV="${TRACE_CSV:-$LIBCACHESIM_DIR/data/twitter_cluster52.csv}"
KEYS="${KEYS:-traces/prod/twitter52_keys.txt}"

LCS_TRACE="${LCS_TRACE:-traces/prod/twitter52.lcs}"

# test every policy at percentage sizes of the total amount of unique keys in the trace
# miss-ratio curves: every policy at sizes that are fractions of the trace's unique keys,
# produces one CSV row per policy/capacity combination
# shape: (trace,policy,fraction,capacity,miss_ratio)
if [[ "${1:-}" == "mrc" ]]; then
  keys_file="$2"
  trace_name="$3"
  out="${MRC_OUT:-benchmarks/miss-ratio-data/mrc.csv}"
  policies=(lru fifo sieve s3fifov0 approx-lru belady)
  fractions=(0.001 0.01 0.05 0.1 0.5)

  unique=$(sort -u "$keys_file" | wc -l) # count unique keys
  [[ -s "$out" ]] || echo "trace,policy,fraction,capacity,miss_ratio" > "$out"

  for f in "${fractions[@]}"; do
    cap=$(awk -v u="$unique" -v f="$f" 'BEGIN { c = int(u * f); print (c < 1) ? 1 : c }') # at least 1
    for p in "${policies[@]}"; do
      echo "=== $trace_name, $p, size $cap ($f) ==="
      # "Cache miss ratio: 0.605149 (605149 / 1000000)" -> field 4 is the ratio
      ratio=$(./build/cachelet-sim "$keys_file" "$p" "$cap" | awk '/miss ratio/ {print $4}')
      echo "$trace_name,$p,$f,$cap,$ratio" >> "$out"
    done
  done
  exit 0
fi

policy="$1"; shift
sizes=("${@:-10 1000 10000}")

if [[ "$policy" == "belady" ]]; then
  sim_args=("$LCS_TRACE" lcs)
else
  sim_args=("$TRACE_CSV" csv -t "time-col=1, obj-id-col=2, obj-size-col=3, obj-id-is-num=1")
fi

for size in ${sizes[@]}; do
  echo "=== $policy, size $size ==="
  "$LIBCACHESIM_DIR/_build/bin/cachesim" "${sim_args[0]}" "${sim_args[1]}" "$policy" "$size" \
      --ignore-obj-size=true \
      "time-col=1, obj-id-col=2, obj-size-col=3, obj-id-is-num=1" 2>/dev/null | grep "miss ratio"
  ./build/cachelet-sim "$KEYS" "$policy" "$size" | grep "miss ratio"
done