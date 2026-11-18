# gyldan-grow-list

Header-only C++23 grow-only lists and ordered histories over a supplied store.
The implemented API and lifetime rules are in [API.md](dev-docs/API.md).
Cross-platform checks and tested limits are in [VALIDATION.md](dev-docs/VALIDATION.md).

Link the CMake target `gyldan::grow_list`. It supports both `add_subdirectory`
and installed `find_package(gyldan-grow-list CONFIG REQUIRED)` consumers.
The default binding uses gyldan-radix-map, store and base; it has no OS code.

Create one shared radix-slot domain per allocation/ID domain and pass it
explicitly when creating lists and histories:

```cpp
#include <gyldan/grow_list/grow_history.h>

using List = gyldan::grow_list::GrowList<Store, std::uint64_t>;
auto domain = List::Domain::create(tx);
auto list = List::create(tx, domain);
auto index = List::append(tx, list, std::uint64_t{42});
auto view = List::view(tx, list);
const auto& value = view.at(index);
```

Lists have immutable branches with reserved child IDs. Small plain values are
stored inline; larger values and references use typed fixed payloads. The shared
radix directory provides snapshot visibility. Views capture their length even
when the same writer appends more entries. History views provide predecessor,
latest and ordered traversal operations, returning borrowed keys/plain values.

See [measured results](dev-docs/RADIX_SLOT_EXPERIMENT.md) for the completed
65,536-append run and cross-platform correctness checks.

## Build and test

With the dependency repositories checked out side by side:

```sh
cmake -S . -B build/experiment -DGYLDAN_DEPENDENCY_ROOT=.. -DCMAKE_BUILD_TYPE=Release
cmake --build build/experiment --config Release --parallel
ctest --test-dir build/experiment -C Release --output-on-failure
```

Tests include store-world model runners, fault injection, captured/published
views, reference payloads, immutable branch checks and package consumers. The
exported model runners in `gyldan/grow_list/testing/model.h` do not require a
particular test framework. Set `GYLDAN_GROW_LIST_BUILD_TESTS=OFF` and
`GYLDAN_GROW_LIST_BUILD_EXPERIMENTS=OFF` for a library-only build.

## Allocation probe

The earlier probe remains separate from the production implementation. Its
token-based reference directory and smaller branch header are described in the
experiment report; its totals are not a benchmark of the production API.

Run the built `grow_slot_experiment` executable without arguments for the
65,536-append experiment; `--small` runs 256 appends. Multi-configuration
generators put the executable under `build/experiment/Release/`.
Output is CSV. All invariants are runtime checks active in Release builds.

`experiments/allocation_model.py` independently predicts the allocation counts
by tracking ownership of radix key prefixes. It can check a measured CSV:

```sh
python experiments/allocation_model.py --check build/experiment/results.csv
```

When Python is available, a second CTest case checks every small C++ measurement
against that model. The model additionally reports fresh versus copied radix
nodes and final reachable object bytes; these are predictions, checked against
the actual creation totals, rather than direct live-memory measurements.

The cases compare immutable grow-list branch widths 2, 16, 64 and 256, with
one or 64 appends per transaction. The radix width stays at its actual default
64 throughout: the two widths are deliberately separate parameters.

The same fixture can be checked across machines using GCI:

```sh
gyldan-gci --repo . --dependency gyldan-radix-map=../gyldan-radix-map --dependency gyldan-store=../gyldan-store --dependency gyldan-base=../gyldan-base --dependency gyldan-testing=../gyldan-testing --dependency gyldan-object-table=../gyldan-object-table --parallel
```

The Object Table dependency is only for the regression that exercises
matching list IDs in independent stores.

GCI runs the small CTest case in Debug and Release. The full allocation run is
separate and retains many old radix allocations; it requires substantially
more memory and time than the small correctness test.

## What is measured

Each branch is a real immutable fixed allocation containing its level and
preassigned child IDs. New entries install inline 64-bit values into tagged
radix slots. Length, root ID and height are three versioned metadata slots.
New branch bindings and new entry bindings use the same radix root, so the
actual map implementation shares copied paths within each transaction.

A replaceable host-memory collaborator records the exact object byte counts
requested by Store. The CSV separates radix branch/leaf creation counts from
grow-list branch creation counts. Counts include both fresh and copied radix
nodes; they are not claims that all creations are copies. The experiment
performs no grow-list branch copies and compares every published branch byte
with its creation image. It also verifies every final ordinal lookup, retained
snapshot lengths and entries, and abandon followed by retry.

The baseline updates only the same three metadata IDs with the same batching.
The incremental column subtracts that baseline from total allocation; shared
paths in the actual run are naturally charged once. This is a defined baseline,
not an assertion that every production object-table workload has that cost.

The inline value is eight bytes, plus an explicit eight-byte discriminator.
History key/value records of other sizes are not measured by this fixture.
Branch slots hold logical tokens, resolved through a fixture-private directory
of real fixed references. This isolates allocation/layout behavior while the
production mixed inline/reference adapter is undecided. It does not validate
holder-dependent mixed reference encoding or durable pointer resolution.

Reported bytes exclude host allocator alignment overhead, Store's runtime
directories, diagnostic buffers and the fixture's reference directory and
branch byte images. They are cumulative persistent-object allocation requests,
not peak process memory or live bytes after reclamation. This in-memory Store
retains its historical allocations until destruction.

This experiment does not implement history predecessor search, captured open
view facades, allocation-failure atomicity, production ID allocator rollback,
multi-list isolation, file persistence or a production object-table adapter.
Those remain acceptance work identified in the decision record.
