# Grow-list and history API

17 November 2026. Implemented header-only C++23 API. This replaces the earlier
chunk-shape/copied-directory proposal. The old allocation probe remains under
`experiments/`; it is not the implementation of this API.

## Ownership and dependencies

`GrowList<S, Entry, Binding = RadixSlots<S>>` and
`GrowHistory<S, Key, Value, Binding = RadixSlots<S>>` take the supplied copying
store and slot binding as template parameters. The default binding uses
gyldan-radix-map over that store's fixed allocations. Consequently the default
production dependency is now radix-map as well as base/store. There are no
generation, segment, object-table, engine or OS dependencies.

The owner creates one `RadixSlots<S>` domain per allocation/ID domain and passes
its runtime `Ref` explicitly to every list/history creation. Lists of different
entry types can share that root. There is no hidden current transaction or
global ID allocator. The domain's copied state contains the stored radix root
and next reserved ID. Its `Ref` and `StoredRef` are supplied-store references.
Publishing or abandoning the supplied transaction publishes or discards that
state along with all list heads.

The default is a standalone slot adapter over a CopyingStore, suitable for the
implemented plain/checking stores. It owns its radix root; it does not reach
inside or modify an object-table implementation. If a production copying
provider already has its own radix ID directory, supply a binding to that
directory instead of stacking the default adapter on top and paying for two
directories. This repository defines/tests the binding boundary; integration
with the not-yet-implemented production object-table/generations provider is
separate work, not something this implementation claims to have completed.

```cpp
using Domain = gyldan::grow_list::RadixSlots<Store>;
using List = gyldan::grow_list::GrowList<Store, std::uint64_t>;
auto domain = Domain::create(tx);
auto list = List::create(tx, domain);
auto index = List::append(tx, list, std::uint64_t{42});
auto captured = List::view(tx, list);
const auto& entry = captured.at(index);
```

Create/publish/abandon calls belong to the supplied store/world. Keep each
transaction object alive while its views and returned borrows are used. View
construction from temporary transactions is deleted.

## Public list operations

- `create(tx, domain, BranchWidth::standard())` creates an empty independent
  copied head, with no grow-list branch or entry slot allocated yet.
- `append(tx, Ref, const Entry&)` returns the previous length as `ListIndex`.
- `view(transaction, Ref)` captures length, root ID/level, width, newest
  entry ID and its physical leaf locator. Both open and published transactions
  are accepted by lvalue.
- `View::length()` returns `ListLength`; `shape()` returns `BranchWidth`;
  `last()` returns an optional last index.
- `at(ListIndex)` returns `store::ReadValue<S, Entry>`: a stored `const Entry&`
  for plain data, or the runtime reference value for a reference entry.
- `for_each(visit)` calls `visit(ListIndex, entry)` over the captured prefix.
- `partition_point(meets)` returns the first false entry index, or the captured
  length when every entry meets the caller's true-prefix/false-suffix predicate.

`ListIndex::first()/at()/next()` and `ListLength::zero()/entries()/holds()/
next_index()/last()` are distinct typed quantities. Iterating a length yields
typed indexes. Empty `ListLength::last()` refuses with `empty_length`.

`BranchWidth::children(n)` accepts powers of two from 2 through 256. The current
default is 16, a conservative initial-space choice rather than a claim of a
universal memory optimum. Shape does not change after creation. Entry-bearing
leaves hold one logical value; the old first/maximum chunk sizes no longer apply.

Views made before later appends in the same writer retain their captured
length and tree root. The current domain root resolves the unchanged IDs of
their original entries. Root growth does not invalidate that prefix. Published
views resolve through their published domain state. A returned open-writer
borrow must be reacquired after the next append; no API promises detection of
arbitrary escaped C++ references. Published borrows live with their transaction.
Using an open view after its transaction closes is refused.

## Public history operations

`GrowHistory` provides the same create/append/view conventions, with
`append(tx, Ref, const Key&, const Value&)`. Key is address-free plain data
whose `<` implements the caller's total order. Values use Store HeldValue.
An equal or decreasing key raises `key_not_greater` before record allocation.
The history remains writable after refusal or abandonment.

History views expose `length`, `shape`, `at`, `latest`, `before`,
`at_or_before`, `for_each_key` and `for_each`. Searches return optional
`Located<S, Key, Value>` with `index()`, borrowed `key()` and Store `value()`.
`for_each` receives a located entry; `for_each_key` receives a borrowed key.
Empty histories and cutoffs before the first entry return no location.

History records are immutable fixed allocations containing the caller's key
and held value. The list currently stores their fixed references through its
generic external-payload path; this incurs a small reference-holder allocation
in addition to the history record. It is an explicit initial implementation
cost, not an inline history-record optimization.

## Persistent representation

The generic domain slot is an eight-byte kind plus a union of eight inline
bytes and a real stored fixed reference. On standard eight-byte reference
bindings this is a 16-byte slot. It contains no runtime address or probe token.
Semantic loading/assignment uses Store codecs; reference preparation validates
the target before any installation. Inline bytes start implicit-lifetime entry
objects through `memcpy` into aligned byte-array storage.

Plain entries of at most eight bytes live directly in these slots. Larger
plain entries and runtime reference entries have immutable typed payload
allocations holding `store::Held<S, Entry>`. Loading a copied reference from
such a payload resolves its target through the supplied transaction as usual.
Null references and all-zero values remain distinct from an absent slot.

A branch is an immutable fixed byte allocation containing five big-endian
words (kind, level, first entry ID, first ordinal, width) followed by its
preassigned child IDs. Its size is `40 + 8*width`, unlike the smaller probe
header. New children populate reserved radix slots; parents never change.
Each branch's first-entry ID is fixed when its first entry is installed. This
is sufficient to search subtree starts without append-dependent counts or
last-key fences. Initial unused child IDs allocate no children or radix entries.

The copied list head contains the domain reference, held entry size, width,
length, root ID/level, direct newest ID and a stored physical leaf/slot locator.
The locator stores references, not another copy of the newest entry. It can
retain an older radix leaf after unrelated lists change the shared directory;
that extra retention is the cost of constant-access newest reads.
Stored metadata is big-endian;
caller plain payload bytes are preserved, including padding. Branch and
reference accesses validate size, kind, level and expected ordinal ranges.

## Search and mutation costs

Let D be grow-list depth, B its width and H the underlying radix height.
Ordinal lookup costs O(D*H) slot-resolution work. Partition/predecessor search
costs O(D*log(B)*H), comparing each candidate child's cached first entry
directly. It does not perform nested ordinal searches. With the standard
64-way radix and 64-bit IDs, H is bounded by 11 independently of history depth.
Latest entry access has no grow-list or radix traversal: it opens the physical
leaf in the captured locator and, when external, its payload. The test checks
exactly one radix allocation read for each numeric newest lookup, with no domain
state reads, even as another list grows the shared map. Reads allocate no scratch
containers or persistent objects.

On the first append in a transaction, the provider copies the list head and
shared domain state once; later appends reuse their owned versions. New branch
and payload allocations are immutable. Only radix paths are versioned below
them. Each append uses an operation-local radix batch to prepare all affected
slots before installing any change. Failed preparation leaves the visible list,
history and other lists unchanged; unreachable private allocations may remain
until provider abandonment/reclamation. Next-ID state advances only at commit.

Reentrant append to the same list from a traversal or partition callback is
refused, including when the traversal uses a published view and the append
uses a writer in the same store. The guard compares both the list reference
and the store owner, so another store can hold a distinct list with the same
local ID. The transaction and published view supply the same store identity
through `owner()`. The stack-local guard detects this without allocating.
Callbacks must not publish, abandon or otherwise invalidate
their transaction while the operation is active. These structures have one
writer per transaction; published reads need no list locks.

## Stored reference facade

Each list/history exports a typed runtime `Ref` and noncopyable `StoredRef`.
Entry types have distinct runtime reference types. Zero-filled StoredRef is
null; `load(view)`, `store(tx, Ref)` and `clear(tx)` use the provider's stored
reference semantics. Preparation for an owning field is:

```cpp
auto prepared = List::StoredRef::prepare_assign(owner_lease.slot(&Owner::list), list);
std::move(prepared).install();
```

An owning object's `MemberLayout` can enumerate this field; its clone hook
preserves the same logical list identity. Ordinary field copying is deleted.
No public operation exposes the private head or copies runtime reference bytes.

## Binding contract and supporting additions

A substitute binding supplies `Ref`, `StoredRef`, runtime `Value`, `Location`,
`StoredLocation` (load/prepare with a single-use install token),
`ReservationCount`, `create(tx)`, `find(view, domain, SlotId)` and an `Edit`.
It also supplies `read_at(view,location)`. Edit supplies `reserve(count)`,
`find(id)`, `set(id,value)`, `prepared_location(id)` and rvalue `commit()`.
Runtime values follow the inline/allocation slot interface in `detail/slot.h`.
Preparation must preserve the old working root on failure and commit all writes
without a later fallible step. IDs are internal domain/transaction-scoped
numbers; discard unpublished reservations after an abandoned edit/transaction.
They are not externally durable smart handles.

The radix additions are `Map::Batch` (set/prepared_root/prepared_location/commit),
`Map::Location` / `Map::read_at` for physical leaf access, and
`Map::StoredRoot::prepare(tx, field, root)`. Batch copies published nodes and
reuses transaction-owned nodes but defers changes to existing owned fields
until commit. Abandoning a batch changes no old root. No other mutation of its
writer/root is allowed between preparation and commit. Failed batches cannot
be reused. Commit is single-use and requires its transaction and leases to
remain open, matching Store's prepared-token precondition.

Store adds `FieldSlot::member(pointer_to_member)` for validated nested stored
fields. Radix distinguishes plain versus semantic held codecs by whether the
held and runtime types differ, allowing the mixed slot codec without pretending
that a mixed value is a raw pointer family. Persistent node restrictions remain.

## Verification and boundaries

`testing/model.h` exports framework-neutral `ListAgainstModel<World,Binding>`
and `HistoryAgainstModel<World,Binding>` runners. They require StoreWorld and
CopyingStore operations and no checking-only counters. Tests instantiate both
on the plain and checking worlds. Additional local cases cover every failing
Store creation and ordinary preparation allocation, history retry, stored
facades, immutable branch images, exact first-copy counts, damaged branches,
all supported widths and growth past 65,536 entries, and allocation-free reads.

This layer does not implement file persistence, segment reclamation, independent
writer merging or cross-process publication. Those belong to the supplied
production provider. The measured probe allocations are not a benchmark of
this fuller representation, whose branch headers and metadata differ.
