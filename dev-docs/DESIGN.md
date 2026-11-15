# gyldan-grow-list design

Status: 16 November 2026. Design for the first implementation. Requirements
are authoritative; new API spelling and the choices identified below are
design proposals. This is documentation, not a claim that code or benchmarks
have been run.

## Responsibility and boundary

This repository owns a grow-only sequence of fixed-size entries and an ordered
history over that sequence. It owns chunk sizing, ordinal lookup, predecessor
search and iteration. It knows nothing about instances, properties, change
numbers, generations, segments, files, journals or Python.

The sole production dependency is [gyldan-store](../../gyldan-store/dev-docs/DESIGN.md).
All storage references, transactions and access operations come from the store
traits. The library is header-only. Tests use the plain and checking stores,
GoogleTest and the workspace's test support; no database or mapped-file build
is needed to test the structures.

The implementation agent may implement this member's headers, tests, local
build integration and documentation. Provider API changes require coordination
with the provider; external dependencies and other repositories are not part of
that assignment. The current task changes only this design document. See the
[shared brief](../../dev-docs/DESIGN_BRIEF.md) and
[contract record](../../dev-docs/DEPENDENCY_CONTRACTS.md).

The engine owns the meaning of an entry, selection of history keys, ownership
of each list, and the roots through which lists are found. Removing or replacing
entries, sharing a list between independently written tiers, reclamation and
storing newest entries inline in the head are outside the first build.

## Decisions and dependency contract

### Fixed chunks and one copied head

Choose the second alternative in the requirements' open decision: **the first
append to a list in a new transaction starts a new fixed chunk**, even if the
previous transaction's final chunk had unused capacity. Further appends in that
transaction may fill its own tail chunk. A full tail starts another chunk.
No append requests writable access to a published chunk or writes beyond an
older transaction's visible length in that chunk. Thus GROW-4's fixed chunks
and GROW-19's stronger immutable-memory rule both hold.

The list head is a copied object reached by one stable `S::ref<Head>`. The store
provides its transaction's private copy once and returns the same copy for
later requests. Internal directory nodes are also copied objects. Entries are
always in fixed chunks; there is no entry cache in the head.

### Store operations consumed

The structures require `CopyingStore`, including its allocation-only subset:

| Operation or guarantee | Use here |
| --- | --- |
| `S::transaction`, `S::published` and transaction identity | Every operation identifies its state; a tail can be extended only by its creating transaction. |
| Runtime/stored copied references | Stable head and directory-node identity; copied references must resolve through the supplied transaction. |
| Runtime/stored fixed references | Immutable data chunks. A runtime reference may be copied; a stored reference is installed through transaction-aware assignment. |
| Read and writable leases | Observe a node; obtain only the transaction's own mutable version. Checked leases reject wrong-domain and expired use. |
| Zeroed, aligned fixed allocation and initialization | Construct a header plus a fixed-size entry array without process addresses or destructors. |
| Prepared, nonthrowing field/reference installation | Complete an append after all allocations and validation succeed. |
| One copied-object copy per transaction | GROW-30 and reuse of already-private directory nodes. |
| Published snapshot stability and abandon isolation | A list's old head, root and chunks remain unchanged. |

These are semantics rather than a competing definition of store signatures.
The provider design owns exact lease, creation and assignment spelling. A
checked borrow cannot promise detection of arbitrary raw references saved by
uncooperative C++ code; raw access remains inside nonescaping callbacks.

**Integration constraint requiring resolution:** the current generations
requirements say rollover seals an older segment immediately and sealed bytes
are never writable. The store requirements also allow a transaction to revisit
its own fixed allocation and require a copied object to keep returning the same
private copy. An append after unrelated allocations can therefore revisit a
head, directory node or tail now in a sealed segment. Checking only the creator
transaction does not resolve that conflict. Store/generations own the resolution
recorded in the shared contract document; grow-list must not add a segment-aware
escape hatch or silently write through a refusal. Ordinary plain/checking-store
implementation and semantic tests can proceed independently. Production
integration requires the provider's accepted mutation/sealing contract and its
rollover tests before this seam is called complete.

### Values, keys and byte representation

`Entry` is an address-free, fixed-size stored value. The caller supplies its
canonical stored representation; the library does not memcpy a native-endian
application object and claim portable bytes. Keys and history values obey the
same rule. Plain-value compiler traits are necessary but cannot prove absence
of embedded addresses or deterministic padding; documented stored-value traits
and explicit field initialization enforce those additional obligations.

Internal counts, indexes, transaction stamps and summaries use the store's
supplied semantic/stored-value facilities, whose underlying canonical scalar
encoding comes from base. No direct dependency on base or a concrete stored
pointer is introduced. No address determines ordering. Reserved fields and
unused allocated bytes are zero, and struct padding is never populated from an
uninitialized runtime object.

For histories, `Key` has a total, deterministic, nonthrowing comparison. Its
stored form must compare by meaning, not accidentally by host byte layout.
Partial orders such as an unadapted floating-point comparison are rejected.
The engine adapts its change-number representation; this repository never
names that type.

## Public behavior and lifetimes

Retain the requirements' proposed `GrowList<S, Entry>` and
`GrowHistory<S, Key, Value>` shape. Creation and append take an open transaction;
`view` takes either an open or published transaction and the list reference.
`ListIndex`, `ListLength`, chunk capacity and directory depth are distinct
semantic quantities with checked arithmetic, never interchangeable integers.

The public operations are:

- `create(tx, shape)` creates an empty head, with no entry chunk allocated.
- `append(tx, ref, entry)` returns the prior length as the new entry's index.
- A list view supplies length, indexed access, optional last index and ordered
  traversal. Resolving its last index has a direct tail path, not a directory
  search. A convenience `latest` accessor may be added without storing an
  inline entry in the head.
- A history append accepts a key strictly greater than the current last key.
  Its view supplies `at_or_before`, `before`, `latest`, key traversal and entry
  traversal, returning the index, key and value together when a match exists.

### Public stored-reference facade

Both `GrowList` and `GrowHistory` export a nested `StoredRef` and its
`ObjectLayout` field policy alongside their runtime `Ref`. These are opaque
facades over the corresponding store reference to the private head; callers
never name `Head`, its object tag or its reference encoding. This is the
provider contract used by the engine's fixed `SlotRecord` and by other owning
store objects. Exact method spelling remains coordinated with gyldan-store.

| Facade operation | Required semantics |
| --- | --- |
| `Ref::null()` and runtime null/equality queries | Freely copyable runtime value; a null reference reaches no list. |
| Zero-filled `StoredRef` | Valid null field without running a writing constructor. Ordinary C++ copy construction/assignment is disabled. |
| `StoredRef::load` | Given the transaction and a validated lease on the containing object, return the corresponding runtime `Ref`; zero gives `Ref::null()`. Access outside an owner lease is not supported. |
| `StoredRef::prepare_assign` | Given an open transaction, the containing object's writable lease and a runtime `Ref`, validate holder ownership, reference compatibility and target visibility, then produce the store's prepared-field token. Null is a supported target. |
| Prepared `install` / prepared clear | Install the validated reference meaning, or null, without allocation, lookup or throwing checks while the preparation's lease and transaction remain valid. |
| Exported field policy | Let `ObjectLayout<Owner>` enumerate this field, zero-initialize it and clone its meaning through validated load plus prepared assignment. |

The underlying stored reference remains private and position-sensitive when
the store binding requires it. `StoredRef` is a stored-object field, **not** a
`PlainValue` suitable for a B+ tree's ordinary value slot. Neither its bytes nor
runtime `Ref` bytes may be memcpy'd into another holder. Its size/alignment are
obtained from the facade type rather than hard-coded in the engine.

Semantic cloning of a containing object preserves the same list identity
within the same store domain and transaction lineage; it does not create a new
list or copy/share its chunks with a second list. In particular, this field
policy cannot implement a tier fork by cloning a reference into another unit.
Such a destination fails provider reference compatibility checks, and the
engine creates independently owned structures for that unit. A `SlotRecord`
may initialize its field once and stay fixed thereafter while the referenced
copied head resolves to each transaction's appropriate version.

An empty list has no last index. An empty history, or a cutoff before every key,
returns no result without an exception. An invalid index, a non-increasing key,
an invalid shape, capacity overflow and incompatible stored-value layout have
named errors. Allocation, transaction-state and damaged-reference errors retain
the store's categories; a missing historical predecessor is not damage.

A published view borrows and pins one transaction token. Construction from a
temporary token is refused unless the view explicitly takes ownership of that
token. References returned by `at` remain valid only while that token is valid.
An open-transaction view is invalidated by the next write to that list or by
transaction end, even when a particular physical address happens to survive.
Checked builds detect stale view use at access boundaries. Cursor state lives
outside the store and never becomes part of a persisted object.

There is one writer per open transaction. Readers need no locks and read only
their captured head and its directory/chunks. No operation implicitly fetches
the newest published state halfway through a traversal. Reentrant mutation from
an iteration callback is refused for the active mutable view.

## Representation and modules

Suggested header boundaries are local implementation choices:

| Header | Responsibility |
| --- | --- |
| `types.h` | Typed indexes/counts, shape validation, errors and arithmetic. |
| `chunk.h` | Chunk header, entry layout, ownership and checked entry access. |
| `directory.h` | Internal append directory, positional/key summaries and traversal. |
| `grow_list.h` | Head, view, append planning and sequence API. |
| `grow_history.h` | Ordered append and predecessor operations using the same directory machinery. |

The persistent objects contain only semantic stored words, stored references
and address-free entry values:

- **Head:** length, shape, directory root and height, direct tail chunk
  reference, tail's first index and used count, and tail creator transaction.
- **Chunk:** creator transaction, first index, capacity, initialized entry count
  and contiguous entries. The stored allocation size is checked against its
  capacity before any access.
- **Directory leaf:** bounded array of chunk descriptors. A descriptor records
  a fixed chunk reference and that chunk's visible entry count. For histories
  it also records the first and last key.
- **Directory branch:** bounded array of copied child references and each
  child's entry count. History branches additionally record key fences.

A design default is 16 entries per directory node; it is a layout parameter
fixed for a created list. Node occupancy and depth are checked on reads in the
checking store. Directory objects contain no entry payload and are not exposed
as a general map API. This private index does not add a dependency on B+ tree
or radix-map repositories.

Shape defaults are deliberately small: first capacity one entry, doubling up
to a configured maximum such as 64 entries. A caller may choose another valid
shape. Restart the growth sequence at the first capacity whenever a transaction
starts its new chunk run for this list. This keeps a workload with one append
per transaction from reserving an increasingly large unused tail. Within one
transaction the next chunk doubles up to the maximum. Shape and transaction
boundaries, never timing or allocator addresses, determine capacities.

The maximum chunk size must be accepted by the store's fixed allocation
contract. Byte-size multiplication, alignment and length increment are checked
before allocation. There is no assumption that a fixed object may straddle
provider allocation boundaries. An unsupported configured size is a named
configuration/allocation failure, not an invitation to introduce segment logic.

## Append algorithm and failure atomicity

An append has a preparation phase followed by a nonthrowing installation phase:

1. Read the current head and check the prospective index, next length and
   shape arithmetic. For history, compare the candidate key with the direct
   tail's final entry before asking for any writable object.
2. Construct a checked append reservation identifying exactly one counted
   index and its prospective length. This is the interpretation of GROW-18's
   “never written before it is counted”: no entry access occurs without the
   reservation, while the list's publicly visible length still remains old.
3. Determine whether the transaction owns a tail with room. Otherwise plan a
   new chunk at the current run's next capacity (or the first capacity for a
   new transaction). Find the rightmost directory path and all needed splits.
4. Prepare every allocation, writable head/path copy and reference-assignment
   validation needed by the operation. Capture all installation targets through
   valid store leases. A failed preparation may leave unreachable storage or
   semantically identical copies owned by the transaction, but changes no entry,
   visible list length, directory summary or history key set.
5. Initialize the reserved entry. For a fresh chunk, initialize its header and
   entry before any list reference exposes it. For the transaction's existing
   tail, the reserved unused slot is legal only under the provider's current
   writable-allocation contract; never extend an earlier transaction's chunk.
6. Install prepared directory references and counts from the leaves upwards;
   then install the head's root/tail metadata and new length. From step 5
   onward, copying stored entry fields and installing prepared fields/references
   must be nonthrowing and allocate nothing. No user callback runs here.
7. Return the reserved index. The next append sees precisely this state.

The writer does not run concurrent reads while installing one operation; the
transaction itself is not a publication boundary. Published readers continue
to use old copied objects throughout. GROW-18 does not authorize exposing an
uninitialized entry by raising visible length before initialization.

Directory growth is ordinary bounded-fanout append: insert a descriptor into
the rightmost leaf, split a full node into balanced bounded nodes, propagate a
new right child upwards, and create a new root only on root overflow. Updating
the owned tail updates that descriptor's count and history fence, then ancestor
summaries. The store copies each touched directory node at most once per
transaction. Retaining a stable node reference does not permit mutation of its
published version.

Preparation needs a bounded runtime path stack whose maximum follows from the
typed length limit and fanout. It does not search or copy all existing entries.
If the provider cannot guarantee nonthrowing prepared installation, that is an
explicit contract failure to resolve before implementing this algorithm; a
catch-and-ignore wrapper is not failure atomicity.

An abandoned transaction exposes none of its private head, directory edits or
new chunks. A later transaction starts from the prior published head, starts
its own chunk run and cannot recover abandoned entries through unused bytes.
The structure does not reclaim failed allocations itself; the store owns that
policy. Logical success after retry is checked separately from byte-for-byte
replay of the same complete operation/failure sequence.

## Lookup, traversal and complexity

Let `n` be visible entries, `c` be visible chunks and `B` the fixed directory
fanout. A directory entry's cardinality includes only entries visible through
the captured head, never a chunk's spare capacity.

- **Length and newest entry:** head metadata gives length and direct tail.
  Nonempty newest access needs one head resolution and one chunk resolution,
  independent of history length. It never walks the directory. A view that
  already holds the head saves that head resolution.
- **Ordinal access:** select the child whose cumulative entry interval contains
  the index, subtract the interval's start, and descend once. At a leaf find the
  chunk descriptor and index directly within its visible entries. Cost is
  `O(log_B c + 1)` node resolutions and at most `B` comparisons per level,
  hence `O(log n)` for fixed fanout. A request for the final index uses the
  direct tail fast path.
- **History predecessor:** if the cutoff admits the direct last key, return it
  immediately. Otherwise descend once by child first/last-key fences to the
  rightmost child that can contain a qualifying key; repeat at the chunk
  directory leaf, then binary-search that chunk's initialized prefix. Use
  lower-bound or upper-bound comparison according to strict `before` versus
  inclusive `at_or_before`. If a chosen interval has no qualifying element,
  take the preceding subtree's final entry using the retained path. It costs
  `O(log_B c + log chunk_capacity)`, bounded by `O(log n)` for valid nonempty
  chunks. Repeated `at(mid)` calls would cost `O(log² n)` and are not used.
- **Traversal:** depth-first traversal of the directory visits descriptors in
  ordinal order, and each chunk's initialized prefix in increasing offset.
  It uses a runtime path stack, no stored forward links and no mutation. It
  visits `O(n + c)` entries/descriptors; key-only traversal does not materialize
  values outside the callback argument.
- **Append:** preparing the rightmost path costs `O(log_B c)` with bounded
  splits and writes one entry. The head is copied once per transaction, even
  when many append calls ask for writable access. Other allocation costs are
  counted separately from head copies.

Successful published reads allocate no heap memory, format no diagnostics and
take no lock. The store's own pointer-resolution cost remains its provider's
obligation. Acceptance uses operation counts and complexity bounds; this design
does not impose an absolute latency or throughput target.

## Requirement coverage and acceptance checks

All suites run as GoogleTest typed tests over the plain and checking stores.
These tests belong here; store contract tests remain owned by gyldan-store.

| Requirements | Design and acceptance |
| --- | --- |
| GROW-1, GROW-2 | Traits-only references and sole production dependency. Build public headers and full suites with only store plus test dependencies; inspect dependencies for model/file types. |
| GROW-3 | Every create, append and view has an explicit transaction; compile-time negative checks reject missing transaction access. Checking store rejects foreign tokens. |
| GROW-4 | One copied head, fixed chunks. Assert head/reference topology and chunk addresses through many appends; old chunks never request writable access after their creating transaction. |
| GROW-10 | Returned indexes equal prior lengths; random append sequences match a vector with no entry replacement API. |
| GROW-11 | Retain a view of every published transaction; later commits and abandoned writes never change its length or entries. |
| GROW-12 | Stored-entry traits reject variable-size ownership and known pointer-bearing types; fixed-size layouts and deterministic byte initialization are tested. |
| GROW-13 | Empty/nonempty length, every valid index, ordered visitation and optional last index match a vector; invalid indexes have named errors. |
| GROW-14 | Test-store counters prove newest-entry cost remains one head plus one chunk resolution for cold views, regardless of directory depth. |
| GROW-15 | Around every chunk/directory split, indexed reads stay within a height-derived bound and return the expected entry. |
| GROW-16 | Empty list allocates no chunk; default one-entry list allocates one-entry storage plus bounded head/directory overhead, never maximum-capacity payload. |
| GROW-17 | Enumerate small first/maximum capacities, transaction boundaries and chunk boundaries; validate capacity sequences and reject invalid/overflowing shapes before mutation. |
| GROW-18 | Guard bytes around allocations and instrumented bounds checks prove every write has a counted reservation and no read exceeds the captured initialized prefix. |
| GROW-19 | Checking store refuses published writes. Hold old snapshots while appending after each transaction; byte-diff all old reachable chunks and ensure they remain unchanged. |
| GROW-20 | Equal and decreasing keys fail before modification; strictly increasing keys append successfully. Include typed minimum/maximum keys and exhaustion. |
| GROW-21 | Inclusive/strict predecessor, newest, key visitation and entry visitation match a sorted vector at exact keys, gaps and both extremes in every snapshot. |
| GROW-22 | Count directory/chunk accesses and comparisons across increasing sizes; assert a bound from tree height plus chunk binary-search depth, not repeated ordinal binary search. |
| GROW-23 | Require deterministic total-order key traits; test custom stored keys and reject unsupported partial-order types. |
| GROW-30 | Count physical copied-head creations: zero for an untouched head, one on first modification of an existing head in a transaction, zero additional copies for later appends; creation of a new head is distinct from copying it. |
| GROW-31 | Replay the same configured operation sequence, including transaction boundaries and injected failures, and compare store calls and initialized bytes. |
| GROW-32 | Create two lists with equal entries; their chunk identities stay disjoint. Copying a `Ref` aliases the same list and is never a new list or tier fork. |

Additional failure suites inject failure at every creation and writable-copy
point, then compare the complete visible list/history with its pre-call model,
retry, publish and inspect all earlier snapshots. Include root growth, leaf
split, new-transaction tail, same-transaction tail, rejected keys, callback
exceptions during read iteration and transaction abandonment. Visit counters
must show that callbacks stop at the captured length.

Stored-reference facade tests put a list/history field inside a fixture's
private `StoreObject`, starting from zero/null, then prepare/install a live
reference and load it through both open and published owner leases. Clone the
fixture with its `ObjectLayout` policy and verify the same logical list is read
without copying private head bytes. Check null assignment, foreign-domain
targets, invalid owner leases and publication/abandon invalidation; a rejected
preparation leaves the old field unchanged. Compile the fixture without access
to `Head`, and reject ordinary copy assignment and use as an ordinary plain
tree value. These tests establish the engine's `SlotRecord` handshake without
adding an engine dependency here.

When the production store contract is resolved, its owner/engine integration
runs these structures with tiny allocation units, forcing rollover between
appends and between preparation steps. It must prove no write reaches sealed
memory and no failure half-installs an append. This integration test is not a
reason for this member's unit tests to depend on generations or mapped files.

## Design rationale

The decisions above apply the shared rationale for
[immutable storage and sealing](../../dev-docs/DESIGN_RATIONALE.md#sealing-and-recovery)
and [counted read costs](../../dev-docs/DESIGN_RATIONALE.md#cost-and-verification).
The store contract and the local algorithms above are sufficient to begin
implementation; unrelated member designs are not required reading.

## Implementation sequence and completion

1. Confirm with store the creation, lease and nonthrowing installation shapes;
   implement typed counts, shape validation, stored-value restrictions and the
   public runtime/stored reference facades with their owner field policies.
2. Implement the empty head and chunks on plain/checking stores; test capacity,
   zero initialization, reservation bounds and transaction ownership.
3. Implement the private directory, ordinal lookup and direct tail. Exercise
   deliberately small fanout to reach several split/root-growth levels.
4. Implement append preparation/installation and systematic fault injection.
   Prove GROW-19 and GROW-30 before building histories on the list machinery.
5. Add key fences and direct predecessor descent; compare against a sorted
   vector over many retained snapshots and adversarial boundaries.
6. Add deterministic mixed-list workloads, no-allocation read checks, stale-view
   tests and syntax-aware source checks required by workspace coding rules.
   Inspect inactive platform-selected sources too, although this member itself
   needs no platform implementation or conditional compilation.
7. Coordinate engine acceptance: histories append one resolved key/value per
   slot change; latest reads use the direct tail; two tiers never share a list.
   Run production rollover integration only after the provider seam is resolved.

Completion means all first-build requirements above have their tests, the
standalone store-only build passes, the provider contracts compile together,
and the engine can consume list/history APIs without repository cycles. Exact
signature spelling may evolve jointly; required semantics may not disappear.

The local GROW-19 alternative is selected here. The only substantive unresolved
integration issue is the provider's immediate-sealing/current-transaction-write
conflict, tracked centrally with its owners. Newest entries inline in the head
remain deferred. No optional optimization or broader dependency change
has become a prerequisite for this member's isolated implementation.
