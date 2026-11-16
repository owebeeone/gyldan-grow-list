# Immutable grow-list branches and versioned radix slots

Decision: selected by the user on 17 November 2026. Following the radix-map
commit, an experimental binding and measured allocation run were added; see
[experiment results](RADIX_SLOT_EXPERIMENT.md). The user then authorized the
production implementation. Its binding, APIs and acceptance work are specified
in [API.md](API.md). The probe required no radix changes; production preparation
adds atomic radix batches and prepared stored-root assignment.

## Selected representation

Use the radix map as the versioning mechanism instead of maintaining a second
copy-on-write directory tree above it. Grow-list branches are immutable after
publication. At branch creation, assign the logical IDs of its future children.
These are reserved numbers, not allocated child objects or populated radix
entries. A future child becomes visible by installing its ID-to-value binding
in the current transaction's radix root. A previously published root continues
to see that ID as absent. Parent bytes and parent links do not change.

Use one logical entry per data leaf as the baseline, replacing the old growing
4-to-4096-entry chunks. Store a suitable small value directly in its radix leaf
slot, avoiding a separate payload allocation. Larger or reference-bearing
values use a lawful stored representation or an allocation reference. The
generic list must retain support for the existing plain/reference value domain;
inline storage is not permission to narrow it to integers.

Retain non-leaf grow-list structure where needed. Branch width is a creation
parameter to evaluate, not a settled choice of two, sixteen or 4096. Wider
immutable branches trade initial space and reserved IDs for fewer levels;
they do not impose repeated branch copying. A published branch cannot be
physically extended in place. Root growth allocates new structure and changes
transaction-visible metadata, rather than rewriting published structure.

Branches must not contain append-dependent counts, last-key fences or mutable
occupancy fields that force them to be rewritten. Derive ordinal ranges from
the fixed geometry, or keep necessary changing metadata in versioned slots.
Length and newest-entry location remain transaction-visible. The mechanism
for snapshotting an already-open view must retain its captured length and root,
not silently follow subsequent appends in the same writer.

## Provider boundary

The existing radix map already accepts plain values and stored references,
supports configurable width and distinguishes absence from zero/null values.
Its keys need no explicit reservation operation: reservation belongs to the
owner's ID allocator. A returned updated radix root must become the writer's
working root; publication and abandonment remain provider responsibilities.

The existing object table maps object IDs to allocation envelopes. It does
not yet expose a mixed inline-value/allocation-reference slot API. Define a
small provider binding for that distinction before implementing this design.
Keep the list generic over its supplied provider; do not reach into a concrete
object table or assume that every CopyingStore exposes its radix root.
Whether the binding introduces a direct radix-map dependency here or is
provided externally must be explicitly reconciled with GROW-1 and GROW-2.
No provider or dependency-contract change is implicitly made by these notes.

If a slot mixes references and data, distinguish them using a lawful stored
tag/layout or a schema known to the owner. An in-word tag consumes payload
bits. Preserving the full 64-bit value domain requires another discriminator
location or a wider slot. Never disguise a process address or copy runtime
reference bytes into a plain numeric slot; holder-aware stored references
still require store preparation, loading and assignment semantics.

Reserve IDs without colliding with other lists or objects. Specify overflow,
rollback and abandoned reservation handling. A missing reserved ID is not an
entry before its successful installation and length advancement. Abandoned
IDs must not let escaped handles resolve to unrelated later values.

## Copying and allocation costs

The goal is no copying of existing grow-list branch or data-leaf objects on
append. This is not a claim of zero copying throughout storage. The radix map
still allocates/copies affected nodes, with each shared path node copied at
most once in a transaction. Inline data occupies radix leaf capacity even
though it has no separate allocation. Published snapshots may retain old
radix nodes; reclamation is a separate policy.

Compare incremental costs against the same transaction workload and existing
object-table workload. Shared radix prefixes already copied in that transaction
must not be charged again. New IDs can nevertheless touch additional radix
leaves/branches and increase retained map size. Reserved numbers do not require
child allocations, but explicitly storing many reserved IDs consumes branch
space. Account for ID allocation state and versioned list metadata too.

The earlier illustrative 16-entry optimum assumed copied directory paths and
growing copied tails. It does not establish an optimum for this representation.
Measure 65,536 appends with several branch widths and transaction batch sizes.
Report actual node layouts, allocated bytes, distinct copied versus fresh radix
nodes, immutable branch allocations, inline/external payload bytes, peak live
bytes and retained snapshots. Keep cumulative allocation distinct from live
memory after reclamation, and isolate test-store administration from persistent
representation bytes. Existing creation counts and path inspection are useful;
add byte-level instrumentation in the experiment/provider rather than changing
the radix algorithm solely for measurement.

## Original implementation checklist

The generic implementation and its verification now resolve these items in
[API.md](API.md) and [VALIDATION.md](VALIDATION.md). The production object-table
binding and mapped-provider integration remain outside this standalone adapter;
they must reuse the provider's directory rather than introduce a second one.

- Replace the old chunk/shape and copied-directory clauses (including GROW-4,
  GROW-17 and GROW-50 through GROW-53), API representation and test matrix.
  Preserve short-list economy, typed metadata and canonical internal bytes.
- Specify the provider's reserved-ID and slot operations, lawful held-value
  representation and explicit dependency boundary. Retain standalone generic
  tests; do not silently add a concrete production-store requirement.
- Show ordinal lookup and ordered traversal over the selected geometry.
  Preserve newest-entry access without traversing the grow-list directory;
  separately report the underlying radix-resolution accesses and their bound.
- Prove history predecessor and partition search costs without mutable branch
  summaries. Repeated ordinal probes through a growing tree can introduce a
  second logarithmic factor. Do not claim the existing logarithmic requirement
  is met without the actual algorithm and counted provider accesses.
- Prepare all fallible allocations, slot installations and metadata changes
  before the nonthrowing append commit. A failure must leave the visible list
  unchanged even after earlier successful appends in the same transaction.
- Test old published snapshots and captured open views, zero/null versus
  absence, reserved-but-unfilled children, root growth, ID boundaries,
  rejected keys, every allocation/preparation failure, abandonment and retry.
  Published branch bytes must remain unchanged throughout.

The architecture is selected and implemented as a generic library with the
standalone radix binding. The initial decision record changed no provider code;
the authorized implementation follow-up adds radix batch/locator APIs and
Store nested-field preparation. It does not implement the separate production
object-table provider or return to the earlier copied-directory design.
