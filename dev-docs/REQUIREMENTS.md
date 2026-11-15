# gyldan-grow-list: requirements

Status: 16 November 2026. Requirements, with proposed interfaces. A signature
marked *proposed* is a starting point for review, not a decision.

## Purpose

gyldan-grow-list is two structures for data that is only ever added to:

- a **grow-only list**: entries are appended and never changed or removed;
- a **keyed history**: a grow-only list of (key, value) entries in rising key
  order, searched by key. A database keeps the history of one property of one
  instance in one, keyed by change number.

## Where it sits

- **Uses:** [gyldan-store](../../gyldan-store/dev-docs/REQUIREMENTS.md), and
  nothing else of gyldan.
- **Used by:** [gyldan-engine](../../gyldan-engine/dev-docs/REQUIREMENTS.md).
  See [the repository map](../../dev-docs/repo-map.md).
- **Rules for the code:**
  [C++ coding standards](../../dev-docs/CPP_CODING_STANDARDS.md).

## Requirements

### Written against a store

- **GROW-1.** Both structures take the store as a template parameter and take
  their pointer types from it. They name no particular pointer, table,
  segment or generation.
- **GROW-2.** They build and run, with their tests, on gyldan-store alone.
- **GROW-3.** Every operation takes the transaction it is done in.
- **GROW-4.** A list is reached by one reference, to its head. The head is a
  copied object. The entries are in chunks, which are fixed objects that
  never move.

### The list

- **GROW-10.** Appending adds one entry at the end and returns its index.
  Nothing else changes an entry.
- **GROW-11.** A transaction reads the list at the length it had when that
  transaction was published. It never sees an entry appended later.
- **GROW-12.** An entry is plain data of a fixed size.
- **GROW-13.** It offers: the length; the entry at an index; visiting every
  entry in order; and the last entry.
- **GROW-14.** Reading the last entry costs the same however long the list
  is. That is the commonest read a database makes.
- **GROW-15.** Reading the entry at an index costs no more than a number of
  steps that grows with the logarithm of the length.
- **GROW-16.** A short list is small. A list of one entry does not cost the
  space of a chunk sized for thousands.
- **GROW-17.** The shape of the chunks (how large the first is, and how large
  they grow) is a parameter.
- **GROW-18.** A list is never written before it is counted and never read
  past its length.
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

### Cost and limits

- **GROW-30.** An append copies the head once in a transaction, however many
  entries the transaction appends to that list.
- **GROW-31.** For the same sequence of operations each structure makes the
  same calls to the store.
- **GROW-32.** Two lists never share chunks. A list belongs to one reference.

## Interface (proposed)

Namespace `gyldan::grow_list`. `S` is the store.

```cpp
class ListIndex;      // typed number: first(), next()
class ListLength;     // typed number: zero(), is_zero(); iteration yields ListIndex
class ChunkShape {    // how chunks grow
public:
    static constexpr ChunkShape doubling(ListLength first, ListLength largest);
    template<class Entry> static constexpr ChunkShape of();
};

template<class S, base::PlainValue Entry>
class GrowList {
public:
    class Ref;         // S::ref to the head; copies freely
    class View;        // the list as one transaction holds it

    static Ref create(typename S::transaction&, ChunkShape = ChunkShape::of<Entry>());

    template<class Transaction> static View view(const Transaction&, Ref);
    static ListIndex append(typename S::transaction&, Ref, const Entry&);
};

template<class S, base::PlainValue Entry>
class GrowList<S, Entry>::View {
public:
    ListLength length() const noexcept;
    const Entry& at(ListIndex) const;
    std::optional<ListIndex> last() const noexcept;
    template<class Visit> void for_each(Visit&&) const;
};

template<class Key, class Value>
struct Located { ListIndex index; Key key; Value value; };

template<class S, class Key, base::PlainValue Value>
class GrowHistory {
public:
    class Ref;
    class View;

    static Ref create(typename S::transaction&, ChunkShape = /* for its entry */);
    template<class Transaction> static View view(const Transaction&, Ref);
    static ListIndex append(typename S::transaction&, Ref, const Key&, const Value&);   // GROW-20
};

template<class S, class Key, base::PlainValue Value>
class GrowHistory<S, Key, Value>::View {
public:
    ListLength length() const noexcept;
    std::optional<Located<Key, Value>> at_or_before(const Key& cutoff) const;
    std::optional<Located<Key, Value>> before(const Key& cutoff) const;
    std::optional<Located<Key, Value>> latest() const;
    template<class Visit> void for_each_key(Visit&&) const;
    template<class Visit> void for_each(Visit&&) const;
};
```

## Tests required

All on the plain store and the test store.

- The chunk arithmetic: for every index up to several chunk boundaries, the
  chunk and place it maps to.
- Many appends across chunk boundaries and across transactions, with every
  published transaction still bounded by its own length.
- The history's searches at every boundary in every published transaction,
  checked against a sorted vector.
- A key that is not greater than the last is refused.
- Cost, using the test store's counts: GROW-14 and GROW-30 hold exactly.
- An abandoned transaction's appends are seen by no one, including the next
  transaction that appends to the same list.
- A failed creation at each point of an append leaves the list as it was.

## Out of scope

- Removing or changing an entry.
- What a database stores in a history.

## Deferred

Not in the first build. Each is an addition that can be made later without
undoing what is built first.

- **Keeping the newest entries in the list's head,** so that GROW-14 needs no
  chunk at all. The first build meets GROW-14 without it.

## Open decisions

1. **How an append meets GROW-19.** A published transaction may hold a chunk
   that still has room. Either the last, partly full chunk is a copied
   object, so that appending to it copies it once in a transaction; or each
   transaction that appends starts a new chunk.
