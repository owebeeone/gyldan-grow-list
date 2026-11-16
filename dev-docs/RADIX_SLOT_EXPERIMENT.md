# Immutable-branch / radix-slot allocation experiment

17 November 2026. Experimental implementation, not a production grow-list or
history API. Radix-map, store and base code were not changed.

## Results

The real C++ radix-map implementation processed 65,536 appends per case, with
immutable grow-list branches and inline eight-byte numeric values. Each mixed
slot has another eight bytes of tag. The radix fanout was 64 in every case.
The full run used MSVC 19.44, Windows x64, Release. All eight cases completed
successfully. The independent Python ownership model agrees with every emitted
size, creation count, baseline and total in the [raw CSV](radix_slots_65536.csv).

These are cumulative persistent-object allocation requests, including old
versions. They are not final live memory, resident process memory or a
production allocator's physical footprint. One MiB is 1,048,576 bytes.

| Grow-list fanout | Grow-list branch bytes | One append/transaction | 64 appends/transaction |
| ---: | ---: | ---: | ---: |
| 2 | 24 | 241.387 MiB | 8.274 MiB |
| 16 | 136 | 235.615 MiB | 6.399 MiB |
| 64 | 520 | 232.387 MiB | 6.308 MiB |
| 256 | 2,056 | 231.694 MiB | 5.419 MiB |

No existing grow-list branch was copied or modified. Every final branch byte
matches its creation image. A binary list allocated 65,535 branches, totaling
1,572,840 bytes (approximately 1.50 MiB); a 256-way list allocated 257 branches,
totaling 528,392 bytes (approximately 0.504 MiB). Radix path copying dominates
cumulative allocation when every append publishes separately. Branch width
256 is best among the four measured choices, not a proven global optimum or
an adopted production default. A large branch costs more for a short list.

The control updates only the three metadata IDs with identical transaction
batching. Its allocations are 66.500 MiB for separate transactions and
1.039 MiB for batches of 64. Subtracting that specified baseline gives:

| Grow-list fanout | Additional bytes, separate transactions | Additional bytes, batches of 64 |
| ---: | ---: | ---: |
| 2 | 174.887 MiB | 7.235 MiB |
| 16 | 169.115 MiB | 5.360 MiB |
| 64 | 165.887 MiB | 5.269 MiB |
| 256 | 165.194 MiB | 4.380 MiB |

The control has no unrelated object-table workload. Production marginal costs
depend on which radix paths that workload already owns; these control numbers
must not be treated as a universal subtraction. Shared paths within each
actual transaction are already reused by the real radix implementation.

## Layout and model

The measured radix header is 32 bytes. With eight-byte child references,
64-way radix branches are 544 bytes. With 16-byte tagged value slots, leaves
are 1,064 bytes: header, eight-byte presence bitmap and 64 slots. An untagged
eight-byte value would give a 552-byte leaf; that is a layout calculation, not
a second full untagged C++ allocation run. If the tree schema determines a
slot's kind, a per-slot tag may be avoidable, subject to the provider contract.

For grow-list branch width B, branch size is 8 + 8B bytes: a level word and
B reserved child IDs. For n entries, fresh grow-list branch count is:

```text
ceil(n/B) + ceil(n/B^2) + ... + 1
```

Stop at the first term equal to one. Root growth reuses earlier branches;
reserved but unpopulated IDs allocate no radix nodes or child objects.

The Python model identifies radix nodes by level and key prefix. It charges a
node once when first populated, and again when first modified in each later
transaction. Subsequent changes to that owned node are free of node allocation.
Root growth is charged explicitly. Thus it counts shared paths once instead
of multiplying independent root-to-leaf update costs.

For this fixture, exact cumulative object allocation is:

```text
544 * radix branches allocated
+ 1064 * radix leaves allocated
+ (8 + 8B) * immutable grow-list branches allocated
```

The model predicts final reachable object bytes of 3,771,472 for binary branches
and 1,633,040 for 256-way branches. These are model-derived current-tree sizes,
not direct measurements of live or resident host memory. Retained snapshots
and this Store's retain-until-destruction policy keep additional versions alive.

## Verification

The 256-append correctness fixture and its independent allocation-model check
passed in both Debug and Release through GCI on all seven configured targets:

- ARM64 Raspberry Pi / GCC 14.2;
- Dabeest Windows x64 / MSVC 19.44;
- Magenta Windows x64 / MSVC 19.33;
- macOS ARM64 and x86_64 under Rosetta / Apple Clang 21;
- WSL x86_64 / GCC 14.3 and Clang 18.

Controller evidence: `~/.gci/runs/20261117-003157-fn6cs2v1/summary.json`;
use its full source snapshot field for authoritative identification. The 65,536
append run was performed on Windows Release, not on all seven targets.
Documentation/results added afterward naturally change later source manifests.

Checks cover every final ordinal value, retained snapshot lengths and entries,
root growth, absence of unfilled slots before installation, unchanged branch
images, and abandonment followed by successful retry. Runtime checks remain
active in Release. The allocation cross-check uses independent prefix/ownership
accounting, not allocator counters copied out of the implementation.

## Limits and next work

The mixed-slot binding stores logical branch tokens and resolves their real
fixed allocations through a fixture-private reference directory. This gives
the stated slot size and real radix allocation behavior; it does not implement
holder-dependent reference serialization or durable mixed-slot access. Its
directory, branch byte images, Store bookkeeping and host alignment overhead
are excluded from object-byte totals. The measured payload is a single numeric
value, not a 16-byte history key/value entry.

The experiment does not establish history predecessor complexity, newest-read
bounds, captured-open-view facades, arbitrary value/reference support,
failure-atomic installation or production ID reservation/rollback. Those
remain requirements in the [selected design](IMMUTABLE_BRANCH_RADIX_SLOTS.md).
The next implementation work is the explicit mixed-slot provider contract and
read/search algorithms; avoid freezing fanout from this one append workload.

See [the README](../README.md) for repeatable build/run commands.
