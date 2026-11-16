# Grow-list implementation validation

17 November 2026. The production headers implement immutable grow-list
branches/reserved IDs, inline small entries, real stored fixed references,
snapshot list/history APIs and a shared slot-domain binding. This is separate
from the earlier allocation probe. See [API.md](API.md) for scope and costs.

## GCI results

The same captured source bundle passed all six registered CTest checks in
both Debug and Release on every configured environment:

| Target | Compiler / architecture | Result |
| --- | --- | --- |
| rpi | GCC 14.2, native ARM64 Debian | Passed |
| win-x86 | MSVC 19.44, Windows x64 / Dabeest | Passed |
| win-x86-magenta | MSVC 19.33, Windows x64 / Magenta | Passed |
| macos-arm | Apple Clang 21, native ARM64 | Passed |
| macos-x86 | Apple Clang 21, x86_64 under Rosetta | Passed |
| wsl-gcc | GCC 14.3, WSL x86_64 | Passed |
| wsl-clang | Clang 18, WSL x86_64 | Passed |

Clang ASan/UBSan passed all six checks in the sanitize configuration through
GCI's separate `wsl-clang-sanitize` target. Compiler warnings are errors on the
production test target. Each public header also compiled by itself.

Evidence in the controller's private run directory:

- Grow-list matrix: `~/.gci/runs/20261117-013737-hglspwnl/summary.json`.
- Grow-list ASan/UBSan: `~/.gci/runs/20261117-013737-euq9rljs/summary.json`.
- Both used source manifest
  `3562ffef7cf170d05aa511751c23a7ce598fa2862b2e9e1e1a00951e37ffc59e`.
- Store regressions: `~/.gci/runs/20261117-011601-a3sgeobp/summary.json`:
  all 54 checks passed in Debug and Release on all seven targets.
- Radix regressions: `~/.gci/runs/20261117-014041-0b280cb7/summary.json`:
  Clang/MSVC passed 44 checks per configuration; GCC passed 43 and retained
  the existing explicit immovable-bit-cast compiler-capability skip.

The GCI working-source bundle included uncommitted provider changes. Doc-only
edits and this record were added afterward and naturally change later manifests.
GitHub Actions was neither triggered nor inspected.

## What the six registered checks cover

`GrowList.production` runs the plain/checking world models plus additional
targeted assertions, with runtime checks enabled in Release:

- Every final ordinal value; captured open-view prefixes through root growth;
  retained published snapshots; mixed lists/history sharing one ID domain;
  abandonment and subsequent valid appends.
- Every partition boundary and history cutoff against a vector model;
  strict keys, rejected-key recovery and accepting a key below an abandoned
  newest key.
- Plain inline zero/short values, nondefault-constructible inline values,
  larger plain values, null/fixed/copied references and history reference
  payloads. Copied targets resolve differently in writer and published views.
- Failure at every Store creation point in tested append/root-growth cases,
  and every ordinary allocation point in preparation, after earlier successful
  writes in the same transaction. Visible prefixes and another list survive;
  retries succeed. History failure sweeps verify no key-order poisoning.
- Dropped radix batches preserve owned working nodes; committed multi-key
  batches handle growth, repeated keys and maximum 64-bit IDs. Widths 2 and
  128 exercise deep paths and partial top digits; the binding uses width 64.
- Byte-for-byte immutability of existing grow-list branches; exact one copied
  head and one copied domain-state object per transaction.
- Stored facade zero-null initialization, prepared assignment, lawful owner
  cloning and clear; runtime references are entry-type-specific.
- Damaged branch kind, width, ordinal range and truncated allocation produce
  named damage reasons before unsafe access.
- No ordinary scratch allocation during reads/traversal/partition/history
  search. Newest numeric reads use exactly one physical radix-leaf access and
  no domain-root access, independent of growing list and radix depths.
- Every allowed grow-list width from 2 through 256; root growth past 65,536
  entries; invalid widths, bounds/null refusals, callback exceptions, reentrant
  append rejection and expired writer views. Compile-time checks reject
  temporary transaction views and persistence of runtime views/locators.

`ImmutableSlots.small` and `ImmutableSlots.independent-allocation-model` retain
the earlier probe plus its independent prefix/ownership allocation model.
They do not claim that the smaller probe header measures production overhead.
`SourceRules` runs gyldan-testing's shared lexical rules. `Consumer.subdirectory`
and `Consumer.package` build/run independent multi-translation-unit consumers;
the latter installs and reloads grow-list, radix-map, store and base packages.

The Windows Debug fault sweep also exposed allocator activity inside checked
container noexcept construction/moves. Preparation storage was changed to
propagate allocation failure without disabling iterator debugging or hiding
the fault-injection case. A test-only termination handler prevents unexpected
termination from opening an unattended modal crash dialog.

## Limits

The standalone binding runs against the implemented plain/checking providers.
The library defines the substitute binding boundary, but a production
object-table/generations provider must connect its existing directory there;
this run does not establish segment rollover, durability, reclamation or
cross-process publication. The physical newest locator can retain an old radix
leaf after unrelated updates. The initial history path has a separate fixed
record and reference-holder allocation. No production memory optimum or durable
mixed-slot format is claimed from the earlier probe's allocation totals.
