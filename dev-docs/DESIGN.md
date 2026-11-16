# gyldan-grow-list design

Status: 17 November 2026. The selected representation is now the
[immutable-branch and radix-slot design](IMMUTABLE_BRANCH_RADIX_SLOTS.md).
The implemented architecture, public interfaces and search algorithm are in
[API.md](API.md). The implementation is header-only and includes a shared
radix-slot binding with real stored references, not the probe's token directory.
That decision supersedes the copied-directory, growing-chunk representation
below. The remaining text is retained as the earlier design baseline; it is
not authorization to implement the superseded representation. Public behavior
and failure guarantees remain applicable unless explicitly reconciled in the
decision record.

Earlier status: 16 November 2026. Design for the first implementation. Requirements
are authoritative; new API spelling and the choices identified below are
design proposals. This is documentation, not a claim that code or benchmarks
have been run.

## Responsibility and boundary

This repository owns a grow-only sequence of fixed-size entries and an ordered
history over that sequence. It owns chunk sizing, ordinal lookup, predecessor
search and iteration. It knows nothing about instances, properties, change
numbers, generations, segments, files, journals or Python.

The direct production dependencies are
[gyldan-store](../../gyldan-store/dev-docs/DESIGN.md) and
[gyldan-base](../../gyldan-base/dev-docs/REQUIREMENTS.md). Store supplies
references, transactions and held-value operations; base supplies typed numbers,
plain-value rules, encoded numeric fields and errors. The library is header-only.
Tests use the plain and checking stores and GoogleTest; optional workspace
helpers cannot be required to build with store and base alone.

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
uncooperative C++ code. In-place plain values use transaction-scoped backing
and the explicit borrowed-value lifetime below; mutation access remains
bounded by its writable lease.

GEN-90 through GEN-96 seal completed segments at publication, not allocation
rollover. A transaction may continue changing its own head, directory nodes and
fixed tail across rollover; abandoning it leaves unpublished space reusable.
The store's writability checks remain authoritative. Integration tests force
rollover during preparation and between appends, then publish or abandon; the
structure requires no segment-aware escape hatch. No sealing conflict remains
in the requirements.

### Values, keys and byte representation

Entries and history values use `store::HeldValue<S, T>` directly: fixed-size
plain data, copied references or fixed references of the same store. Chunks
hold `store::Held<S, T>`; access gives the store's `ReadValue`, an in-place
`const T&` for plain data or a runtime reference by value. Null references are
ordinary entries. Semantic cloning/assignment re-encodes stored references for
their holder and never copies runtime reference bytes into storage. The library
defines no competing entry/value concept or read type.

Caller-supplied plain entries, keys and values retain their bytes. Internal
lengths, indexes, entry sizes, transaction stamps, shapes and directory summaries
use base's big-endian numeric fields; there is no byte-order marker. Structural
padding and unused slots begin zeroed. Entries, keys or values aligned more
strictly than eight bytes are rejected at compile time under the base rule.

History keys are plain values with a total order. Their comparison operates on
meaning, not host byte layout. A comparison exception during preparation leaves
the history unchanged. The library does not add a nonthrowing-comparator
requirement. The engine selects its key type; this repository never names it.

## Public behavior and lifetimes

Retain the requirements' proposed `GrowList<S, Entry>` and
`GrowHistory<S, Key, Value>` shape. Creation and append take an open transaction;
`view` takes either an open or published transaction and the list reference.
`ListIndex`, `ListLength`, chunk capacity and directory depth are distinct
semantic quantities with checked arithmetic, never interchangeable integers.

The public operations are:

- `create(tx, shape)` creates an empty head, with no entry chunk allocated.
- `append(tx, ref, entry)` returns the prior length as the new entry's index.
- A list view supplies length, shape, indexed access, optional last index,
  ordered traversal and logarithmic partition-point search. Resolving its last index has a direct tail path, not a directory
  search. A convenience `latest` accessor may be added without storing an
  inline entry in the head.
- A history append accepts a key strictly greater than the current last key.
  Its view supplies `at_or_before`, `before`, `latest`, key traversal and entry
  traversal, returning the index, key and value together when a match exists.
  It also supplies indexed access to a previously returned index. Plain values
  are borrowed in place; reference values are returned in runtime form.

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

Every view borrows its transaction; constructing a view from a temporary
transaction is rejected at compile time. A published view and every value it
gives remain valid while that transaction is held, including after the view is
destroyed. The provider's transaction-scoped backing/lease preserves in-place
plain values rather than restricting them to a short callback lifetime.

An open-transaction view captures the list's length when created. Later appends
never enlarge that view or invalidate the view object: it can still read its
original prefix. References or located values previously returned by the view
are invalidated by the next append to that list, as GROW-41 allows. A new access
through the older view obtains a fresh borrow bounded by its captured length.
It keeps the list reference, shape, captured length and captured tail metadata;
lookup resolves the transaction's current append-only directory and clips it to
the captured prefix. Thus a later directory-root split cannot lose entries from
an older view. The fixed-chunk choice keeps every entry at the same address
within and across transactions; it does not extend a borrow past transaction end.

Null or absent-list view creation propagates the store's named reasons. Indexed
access at or past captured length raises `index_past_length`. `ListLength`
provides membership, next index and last index, refusing an empty last with
`empty_length`. Iterating a length yields typed indexes. An invalid runtime
shape raises `impossible_shape`; non-increasing history keys raise
`key_not_greater` without changing staged work, and a later larger key can still
be appended in that transaction. After abandonment, comparisons again use the
published newest key, so keys below abandoned additions are accepted.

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

- **Head:** entry size, length, shape, directory root and height, direct tail chunk
  reference, tail's first index and used count, and tail creator transaction.
- **Chunk:** creator transaction, first index, capacity, initialized entry count
  and contiguous entries. The stored allocation size is checked against its
  capacity before any access.
- **Directory leaf:** bounded array of chunk descriptors. A descriptor records
  a fixed chunk reference and that chunk's visible entry count. For histories
  it also records the first and last key.
- **Directory branch:** bounded array of copied child references and each
  child's entry count and terminal-entry location. History branches additionally
  record key fences. Terminal locations let generic partition search test a
  subtree's last entry in constant work without a nested ordinal lookup.

A design default is 16 entries per directory node; it is a layout parameter
fixed for a created list. Node occupancy and depth are checked on reads in the
checking store. Directory objects contain no entry payload and are not exposed
as a general map API. This private index does not add a dependency on B+ tree
or radix-map repositories.

A shape's capacities are powers of two, first no larger than maximum and
maximum no greater than 2^32 entries. The default is four entries first and a
maximum of the largest power-of-two entry count fitting in 64 KiB, never below
four; a 16-byte entry therefore uses 4 and 4096. Shape exposes both capacities
and equality, and a view reports the creation shape.

Each successive chunk doubles the previous chunk's capacity until the maximum,
then stays at that maximum. The sequence follows the list's chunk ordinal and
does not restart at transaction boundaries. A new transaction may leave unused
slots in its predecessor's chunk, so the directory records actual chunk starts
and visible counts; the entry index alone does not identify a chunk. This is
the selected second alternative for GROW-19. A short list still starts with four
entries of payload capacity, never the maximum-sized chunk. A caller may select
another valid shape, including one-entry chunks for stress tests.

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
2. Construct a checked append reservation identifying exactly one unused
   slot and its prospective length. GROW-18 requires writing the entry before
   counting it: the visible length remains old throughout preparation and
   initialization, and readers never access the reserved slot early.
3. Determine whether the transaction owns a tail with room. Otherwise plan a
   new chunk at the next capacity in the list's shape sequence. Find the rightmost directory path and all needed splits.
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
its next chunk at the shape position following the published tail and cannot
recover abandoned entries through unused bytes.
The structure does not reclaim failed allocations itself; the store owns that
policy. Logical success after retry is checked separately from byte-for-byte
replay of the same complete operation/failure sequence.

## Lookup, traversal and complexity

Let `n` be visible entries, `c` be visible chunks and `B` the fixed directory
fanout. A directory entry's cardinality includes only entries visible through
the captured head, never a chunk's spare capacity.

- **Length and newest entry:** head metadata gives length and direct tail.
  Nonempty newest access resolves the captured tail directly, independent of
  history length. Cold view creation additionally validates the head and
  directory-root metadata in constant work. Neither path walks the directory;
  counters include that fixed validation overhead.
- **Ordinal access:** select the child whose cumulative entry interval contains
  the index, subtract the interval's start, and descend once. At a leaf find the
  chunk descriptor and index directly within its visible entries. Cost is
  `O(log_B c + 1)` node resolutions and at most `B` comparisons per level,
  hence `O(log n)` for fixed fanout. A request for the final index uses the
  direct tail fast path.
- **Partition point:** the predicate is true for a prefix and false thereafter.
  At each directory branch test each child's terminal entry in order, skipping
  an all-true child and descending into the first child whose final entry is
  false. Clip the last candidate to the view's captured length; its terminal
  test uses the captured tail location when the current subtree extends beyond
  that prefix. At the selected chunk binary-search its visible entries. This takes `O(B log_B c + log n)`
  predicate/access work for fixed fanout and returns captured length when all
  entries meet the condition, or zero for an empty view. It does not perform
  repeated root-based ordinal searches.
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

At view creation validate the head's entry size and shape, the directory root's
kind/count summaries and the required direct tail. A mismatched entry size or
missing counted chunk is `base::Damaged(inconsistent)`; an impossible recorded
shape is `invalid_value`; an object that is not a chunk index is `unknown_kind`.
Every directory node and chunk opened during access validates its kind, counts
and interval bounds before indexed reads. This is bounded validation at access
boundaries, not an eager walk of the entire history on every newest-entry read.
The corruption fixtures exercise each specified case at the boundary that
opens its metadata, including view creation for damaged head/root/tail facts.

## Requirement coverage and acceptance checks

Reusable list/history model suites are GoogleTest typed tests over worlds and
run with plain/checking stores. Counter, damage and layout tests remain local
suites, keeping the exported model tests limited to the provider contract and
four lifecycle calls. These tests belong here; store conformance stays in store.

| Requirements | Design and acceptance |
| --- | --- |
| GROW-1, GROW-2 | Traits-only references; compile public headers and full suites with store and base alone, without model/file types. |
| GROW-3 | Explicit transactions; reject missing, foreign and temporary tokens at the appropriate boundary. |
| GROW-4 | One copied head and fixed chunks; chunk addresses persist; no published chunk gets writable access. |
| GROW-5 | Inspect known lengths, shapes, entry sizes and index fields as big-endian bytes; preserve caller plain bytes. |
| GROW-10, GROW-11 | Random appends match vectors in every open and retained published transaction; abandoned additions disappear. |
| GROW-12, GROW-27, GROW-33 | Plain entries and copied/fixed references, including null, round-trip using store Held/ReadValue; history reference payloads too. |
| GROW-13, GROW-14 | Length/index/traversal/last match a vector; newest access including cold-view validation has a fixed access bound independent of directory depth. |
| GROW-15, GROW-16, GROW-17 | Height-bounded ordinal reads; four-entry default first chunk; shape and partial-chunk boundaries across transactions. |
| GROW-18, GROW-19 | Instrument initialization before count publication and bounded reads; byte-diff all old reachable chunks after appends. |
| GROW-20, GROW-24, GROW-25 | Equal/decreasing keys refuse without damage; later valid append succeeds in the same transaction; abandon then append a key below the abandoned newest. |
| GROW-21, GROW-22, GROW-23 | Total-order keys; before/at-or-before/latest and both traversals match a sorted vector; count single-descent bounds at all cutoffs. |
| GROW-26 | Lookup returns index/key/value; indexed history lookup agrees; plain payload address is the stored entry's address. |
| GROW-30, GROW-31, GROW-32 | Exact one-head-copy per transaction; deterministic store calls; disjoint chunks for independently created lists. |
| GROW-34 | Compile-time rejection of entries, keys and values aligned above eight bytes. |
| GROW-40, GROW-41 | Older open views keep captured lengths through appends and directory-root splits; returned borrows follow transaction/next-append lifetimes; temporary construction fails. |
| GROW-42, GROW-43, GROW-44, GROW-45 | Every partition boundary including empty/all-true; named index/null/absent errors; entries retain their physical address in and across transactions. |
| GROW-50, GROW-51, GROW-52, GROW-53 | Global doubling sequence capped at maximum; 16-byte default 4/4096; each invalid shape, shape equality and view reporting. |
| GROW-54 | Membership, next/last index and length iteration; empty last gives its named error. |
| GROW-60, GROW-61 | Head stores entry size/shape; corrupt each size, shape, required-chunk and index case and assert its named damage reason. |
| GROW-70, GROW-71 | Export list/history model suites as world-typed headers using only CopyingStore plus begin/publish/abandon/latest; minimal world has no checking counters. |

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

The production store owner/engine integration runs these structures with tiny
allocation units, forcing rollover between appends and between preparation steps. It verifies writable own allocations
until publication, no writes after sealing, abandonment and reuse, and no
half-installed append on failure. This integration test is not a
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
6. Export the model suites; add deterministic mixed-list workloads,
   no-allocation read checks, captured-view and borrowed-value lifetime tests,
   and syntax-aware source checks required by workspace coding rules.
   Inspect inactive platform-selected sources too, although this member itself
   needs no platform implementation or conditional compilation.
7. Coordinate engine acceptance: histories append one resolved key/value per
   slot change; latest reads use the direct tail; two tiers never share a list.
   Run production rollover, publication and abandoned-space reuse integration.

Completion means all first-build requirements above have their tests, the
standalone store-and-base build passes, the provider contracts compile together,
and the engine can consume list/history APIs without repository cycles. Exact
signature spelling may evolve jointly; required semantics may not disappear.

The local GROW-19 alternative is selected here: fixed chunks retain entry
addresses, and partial chunks require explicit directory starts/counts. The
provider publication contract is settled; its implementation still needs the
integration checks above. Newest entries inline in the head remain deferred.
No optional optimization or broader dependency change has become a prerequisite for this member's isolated implementation.
