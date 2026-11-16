# gyldan-grow-list: requirements

Status: 17 November 2026. Implemented using the selected
[immutable-branch and radix-slot representation](IMMUTABLE_BRANCH_RADIX_SLOTS.md).
The representation and dependency clauses below are reconciled with that
decision. [API.md](API.md) specifies the implemented interfaces, provider binding,
cost bounds and lifetimes. The proposed interface block at the end is retained
as historical context and is superseded by API.md.

Earlier status: 16 November 2026. Requirements, with proposed interfaces. A signature
marked *proposed* is a starting point, not a decision.

## Purpose

gyldan-grow-list is two structures for data that is only ever added to:

- a **grow-only list**: entries are appended and never changed or removed;
- a **keyed history**: a grow-only list of (key, value) entries in rising key
  order, searched by key. A database keeps in one the values one thing has
  had, keyed by a number that rises with each change.

## Where it sits

- **Uses:** [gyldan-store](../../gyldan-store/dev-docs/REQUIREMENTS.md),
  [gyldan-base](../../gyldan-base/dev-docs/REQUIREMENTS.md) directly, for
  typed numbers, the plain-value rule, the numbers with a fixed byte order
  and the shared error, and [gyldan-radix-map](../../gyldan-radix-map/dev-docs/API.md)
  for the default slot binding. No concrete generations/object-table provider.
- **Used by:** [gyldan-engine](../../gyldan-engine/dev-docs/REQUIREMENTS.md).
  See [the repository map](../../dev-docs/repo-map.md).
- **Rules for the code:**
  [C++ coding standards](../../dev-docs/CPP_CODING_STANDARDS.md).

## Requirements

### Written against a store

- **GROW-1.** Both structures take the store as a template parameter and take
  their pointer types from it. They name no particular pointer, table,
  segment or generation.
- **GROW-2.** They build and run on base/store plus the supplied slot binding.
  The default binding additionally requires radix-map; it requires no production
  files, segments, generations or object-table implementation.
- **GROW-3.** Every operation takes the transaction it is done in.
- **GROW-4.** A list is reached by one typed reference to its copied head. It
  explicitly belongs to a shared slot domain. Grow-list branches are immutable
  fixed allocations with reserved child IDs; one logical entry occupies each
  data leaf. Small plain values are inline radix data; other values have fixed
  typed payloads. No copied directory or growing data chunk is required.
- **GROW-5.** Every number a list keeps in its head, in its index of chunks
  or beside the entries of a chunk (a length, an entry size, a shape) is held
  in gyldan-base's numbers with a fixed byte order, which is big-endian
  (BASE-40). Nothing a list stores records a byte order. A caller's plain
  entry, key and value are held as the bytes the caller gives.

### The list

- **GROW-10.** Appending adds one entry at the end and returns its index.
  Nothing else changes an entry.
- **GROW-11.** A transaction reads the list at the length it had when that
  transaction was published. It never sees an entry appended later.
- **GROW-12.** An entry is of a fixed size. It is plain data, or a reference
  of the same store: to a copied object or to a fixed object. That is what
  gyldan-store lets a structure hold (STORE-16).
- **GROW-13.** It offers: the length; the entry at an index; visiting every
  entry in order; and the last entry.
- **GROW-14.** Reading the last entry costs the same however long the list
  is. That is the commonest read a database makes.
- **GROW-15.** Reading the entry at an index costs no more than a number of
  steps that grows with the logarithm of the length.
- **GROW-16.** A short list is small. A list of one entry does not cost the
  space of a chunk sized for thousands.
- **GROW-17.** Immutable branch width is a creation parameter; entry leaves
  contain a single logical value. Shape never changes after creation.
- **GROW-18.** An entry is written before it is counted, and a list is never
  read past its length.
- **GROW-19.** An append never writes into memory that a published
  transaction can reach.

### The keyed history

- **GROW-20.** Appending takes a key strictly greater than every key the
  history holds, and refuses any other.
- **GROW-21.** It offers: the newest entry with a key at or before a given
  key; the newest entry with a key before a given key; the newest entry;
  visiting every key; and visiting every entry.
- **GROW-22.** A search costs no more than a number of steps that grows with
  the logarithm of the length.
- **GROW-23.** A key is plain data with a total order.
- **GROW-24.** An append with a key that is not greater than the newest, an
  equal key included, is refused with a named error. It appends nothing, and
  the history takes further appends in the same transaction.
- **GROW-25.** After an abandoned transaction a history accepts any key
  greater than its published newest key, including keys below those the
  abandoned transaction appended.
- **GROW-26.** A lookup gives the entry's index, its key and its value. A
  plain value is given where the list holds it, not as a copy. The history's
  view also gives the entry at an index a lookup returned.
- **GROW-27.** A history's value is what a list's entry may be (GROW-12,
  GROW-33): plain data, or a reference of the same store.

### Cost and limits

- **GROW-30.** An append copies the head once in a transaction, however many
  entries the transaction appends to that list.
- **GROW-31.** For the same sequence of operations each structure makes the
  same calls to the store.
- **GROW-32.** Two lists have independent heads, branches and entry slots.
  Their ID namespace/radix domain is intentionally shared by the owner.
- **GROW-33.** An entry that is a reference is held in its payload in the
  reference's stored form. It is given to the list, and read back from it, in
  the runtime form. A null reference is an entry like any other (STORE-17).
- **GROW-34.** An entry, a key or a value that needs a stricter alignment than
  a word of eight bytes is refused at compile time. This is the plain-value
  rule of gyldan-base (BASE-50).

### Views

- **GROW-40.** A view is the list as one transaction holds it. A view made in
  the open transaction holds the list at the length it had when the view was
  made: that transaction's earlier appends are in it, later ones are not.
- **GROW-41.** A view refers to its transaction and does not outlive it.
  Making a view from a temporary transaction does not compile. What a view
  gives stays valid for as long as its published transaction is held, and in
  the open transaction until the next append to that list.
- **GROW-42.** For a list whose entries are partitioned by a caller's
  condition, every entry that meets it ahead of every entry that does not, a
  view gives the first index whose entry does not meet it, or the index after
  the last entry when all meet it. That costs no more than a number of steps
  that grows with the logarithm of the length.
- **GROW-43.** Reading the entry at an index at or past the view's length is
  refused with a named error.
- **GROW-44.** A published transaction reads an entry at one place for that
  transaction's lifetime. Open borrows follow GROW-41. Inline entries may move
  between transaction versions of radix leaves; immutable external payloads
  retain their allocation. Neither is an invitation to mutate published bytes.
- **GROW-45.** A view through a null reference, or of a list the transaction
  does not have, is refused with the store's named reasons (STORE-14).

### Shapes and lengths

- **GROW-50.** Branches have a fixed width and implicit ordinal ranges.
  Increasing list length may allocate new branches/root levels but never
  changes a published branch. Child IDs can exist before their radix binding.
- **GROW-51.** The initial branch-width default is 16; this is not a claim of
  optimal memory for all workloads. There is no preallocated large data chunk.
- **GROW-52.** Width must be a power of two from 2 through 256 inclusive;
  impossible widths and exhausted size/ID arithmetic have named refusals.
- **GROW-53.** BranchWidth compares for equality; a view reports its creation
  width. Every internal level uses that width.
- **GROW-54.** A list length says whether it holds a given index, and gives
  the index the next appended entry will take and the index of the last
  entry. The last index of an empty length is refused with a named error.

### Damaged contents

Stored bytes that are not what the list wrote are refused with the shared
error of gyldan-base (BASE-61), each with one of its named reasons (BASE-63).

- **GROW-60.** A list's head records its entry size and its shape.
- **GROW-61.** A view is refused as damaged when the head is of another entry
  size, records an impossible shape, counts a chunk it does not have, or has a
  damaged index of chunks.

### Tests another repository runs

- **GROW-70.** The test of a list and of a history against a model in memory
  is supplied in a form another repository can run on a store of its own. It
  is a typed test over worlds (TEST-2). A world names a store that offers
  copied objects, and how a transaction on it is opened, published, abandoned
  and held.
- **GROW-71.** That test asks nothing of a store beyond gyldan-store's
  definition and those four calls. It uses no counts and nothing else that
  only the test store has.

## Earlier interface proposal (superseded by API.md)

Namespace `gyldan::grow_list`. `S` is the store.

```cpp
class ListIndex;      // typed number: first(), next()
class ListLength {    // typed number: zero(), is_zero(); iteration yields ListIndex
public:
    constexpr bool holds(ListIndex) const noexcept;      // GROW-54
    constexpr ListIndex next_index() const noexcept;     // the index the next entry will take
    constexpr ListIndex last() const;                    // refused for an empty length
};
class ChunkShape {    // how chunks grow (GROW-50 to GROW-53)
public:
    static constexpr ChunkShape doubling(ListLength first, ListLength largest);   // refused unless GROW-52 holds
    template<class Entry> static constexpr ChunkShape of();                        // the default (GROW-51)
    constexpr ListLength first() const noexcept;
    constexpr ListLength largest() const noexcept;
    friend constexpr bool operator==(const ChunkShape&, const ChunkShape&) noexcept;
};

// What a list holds as an entry, and a history as a value (GROW-12, GROW-33,
// GROW-34), is gyldan-store's store::HeldValue: plain data, or S::ref<T> or
// S::fixed_ref<T>. `Entry` names the runtime form. A chunk holds it as
// store::Held<S, Entry>, and reading it gives store::ReadValue<S, Entry>:
// `const Entry&`, in place, for plain data; the runtime form, by value, for a
// reference. The list defines no concept and no read type of its own for
// them. A history's key is a base::PlainValue with a total order (GROW-23).

template<class S, store::HeldValue<S> Entry>
class GrowList {
public:
    class Ref;         // S::ref to the head; copies freely
    class View;        // the list as one transaction holds it (GROW-40)

    static Ref create(typename S::transaction&, ChunkShape = ChunkShape::of<Entry>());

    // Does not compile for a temporary transaction (GROW-41).
    template<class Transaction> static View view(const Transaction&, Ref);
    static ListIndex append(typename S::transaction&, Ref, const Entry&);
};

template<class S, store::HeldValue<S> Entry>
class GrowList<S, Entry>::View {
public:
    ListLength length() const noexcept;
    ChunkShape shape() const noexcept;                            // GROW-53
    store::ReadValue<S, Entry> at(ListIndex) const;               // refused at or past the length (GROW-43)
    std::optional<ListIndex> last() const noexcept;
    template<class Visit> void for_each(Visit&&) const;           // visit(ListIndex, entry), in order
    template<class Meets> ListIndex partition_point(Meets&&) const;   // GROW-42
};

template<class S, class Key, class Value>
class Located {       // where a lookup landed (GROW-26); valid as its view is
public:
    ListIndex index() const noexcept;
    const Key& key() const noexcept;
    store::ReadValue<S, Value> value() const noexcept;            // a plain value in place, not a copy
};

template<class S, class Key, store::HeldValue<S> Value>
class GrowHistory {
public:
    class Ref;
    class View;

    static Ref create(typename S::transaction&, ChunkShape = /* for its entry */);
    template<class Transaction> static View view(const Transaction&, Ref);
    static ListIndex append(typename S::transaction&, Ref, const Key&, const Value&);   // GROW-20, GROW-24
};

template<class S, class Key, store::HeldValue<S> Value>
class GrowHistory<S, Key, Value>::View {
public:
    ListLength length() const noexcept;
    std::optional<Located<S, Key, Value>> at_or_before(const Key& cutoff) const;
    std::optional<Located<S, Key, Value>> before(const Key& cutoff) const;
    std::optional<Located<S, Key, Value>> latest() const;
    Located<S, Key, Value> at(ListIndex) const;                   // refused at or past the length
    template<class Visit> void for_each_key(Visit&&) const;
    template<class Visit> void for_each(Visit&&) const;
};

enum class ListFault {
    index_past_length,    // GROW-43
    empty_length,         // GROW-54
    impossible_shape,     // GROW-52
    key_not_greater,      // GROW-24
};
class InvalidListUse : public std::logic_error {
public:
    ListFault fault() const noexcept;
};
```

Damaged contents are refused with `base::Damaged` and one of its reasons:

| Reason | What the list found |
| --- | --- |
| `inconsistent` | A head of another entry size; a head that counts a chunk it does not have |
| `invalid_value` | A head that records an impossible shape |
| `unknown_kind` | An index of chunks that is not one |

The model test of GROW-70 is a header among this repository's tests:

```cpp
namespace gyldan::grow_list::model_test {

// What the test asks of a world: `World::store`, a store::CopyingStore, and a
// way to open, publish, abandon and hold a transaction on it, as the plain
// store of gyldan-store offers one: begin(), publish(transaction&&),
// abandon(transaction&&) and latest().
template<class World> concept ListWorld = /* ... */;

template<ListWorld World> class ListAgainstModel;      // typed test suites over worlds (TEST-2)
template<ListWorld World> class HistoryAgainstModel;

}
```

## Tests required

All on the plain store and the test store.

- Against a model in memory, a vector for a list and a sorted vector for a
  history: random appends over many transactions, some of them abandoned, in
  several shapes. Every published transaction, and the open one, is read at
  every index and searched at every boundary, and gives what the model held
  at that transaction. This is the model test of GROW-70: it is written over
  a world, and is run here in a world for each of the two stores.
- GROW-71: the model test builds in a world whose store offers the store's
  definition and the four calls, and nothing more.
- GROW-5: a head that holds a known length and shape has those numbers in its
  bytes most significant first.
- Where an entry is: for every index up to several chunk boundaries, in
  several shapes, the entry read at the index is the entry appended at it.
  Where an entry's chunk follows from the shape and the index alone (open
  decision 1), that arithmetic is checked for every such index (GROW-50).
- Shapes and lengths: the default branch width is 16;
  each kind of shape GROW-52 refuses; a length's questions, iterating a
  length, and the last index of an empty length refused (GROW-54).
- Many appends across chunk boundaries and across transactions, with every
  published transaction still bounded by its own length, an index at or past
  that length refused in every view (GROW-43), and every entry read at the
  place it was read before (GROW-44).
- The open transaction reads each of its own appends at once, and a view it
  made earlier does not (GROW-40).
- A newly created list: zero length, no entry visited, the search of GROW-42
  giving the first index, every history lookup giving none, and the first
  entry refused.
- The search of GROW-42 at every boundary in every published transaction,
  checked against a sorted vector.
- The history's searches at every boundary in every published transaction,
  checked against a sorted vector. A value found is the entry the list holds,
  not a copy (GROW-26).
- A key that is not greater than the last is refused, for an equal key and
  for a smaller one. A greater key is then appended in the same transaction,
  and the refusal holds again in the next (GROW-24).
- A list of references to copied objects, a list of references to fixed
  objects, and a history whose value is a reference: each entry is read back
  equal to what was appended, a null reference included.
- Cost, using the test store's counts: GROW-14 and GROW-30 hold exactly.
- Several lists side by side in one store: a transaction copies the heads of
  the lists it appends to and nothing of any other list (GROW-30, GROW-32).
- A list with one entry in each chunk and hundreds of chunks, appended within
  transactions and across them, so that its index of chunks outgrows itself
  many times.
- A list growing past 65,536 entries, exercising supported widths, root
  growth and a newest-read count independent of directory/radix depth.
- An abandoned transaction's appends are seen by no one, including the next
  transaction that appends to the same list.
- After an abandoned transaction a history accepts keys below those the
  abandoned transaction appended (GROW-25).
- A failed creation at each point of an append leaves the list as it was.
- Every case of GROW-61 is refused with its reason, and a view through a null
  reference is refused (GROW-45).
- The compile-time refusals of GROW-34 and GROW-41.

## Out of scope

- Removing or changing an entry.
- What a database stores in a history.

## Deferred

Not in the first build. Each is an addition that can be made later without
undoing what is built first.

- **Keeping the newest entries in the list's head,** so that GROW-14 needs no
  chunk at all. The first build meets GROW-14 without it.

## Earlier chunk decision (superseded)

The immutable-branch/radix-slot decision supersedes both alternatives below.
Plain inline entries can move between transaction versions of radix leaves;
published transaction borrows remain stable. External immutable payloads retain
their allocation. There is no partial grow-list chunk to extend or copy.

1. **How an append meets GROW-19.** A published transaction may hold a chunk
   that still has room. Either the last, partly full chunk is a copied
   object, so that appending to it copies it once in a transaction; or each
   transaction that appends starts a new chunk. The answer also settles:
   - whether an entry keeps its place from one transaction to the next
     (GROW-44). It does under the second option. Under the first, an entry in
     the last chunk moves each time a transaction appends, until that chunk
     is full;
   - whether an entry's chunk follows from the shape and the index alone
     (GROW-50). It does under the first option. Under the second, chunks are
     left partly filled, so the list must also record where each chunk
     starts, and GROW-15 and GROW-16 must still hold.
