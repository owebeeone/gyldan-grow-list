#pragma once
#include <concepts>
#include <optional>
#include <gyldan/grow_list/grow_list.h>

namespace gyldan::grow_list::detail {
template <class S, class Key, class Value> struct HistoryRecord {
    static constexpr auto store_type = store::ObjectType::named("ghentry");
    Key key;
    store::Held<S, Value> value;
};
} // namespace gyldan::grow_list::detail

namespace gyldan::store {
template <class S, class Key, class Value>
struct ObjectLayout<grow_list::detail::HistoryRecord<S, Key, Value>, S> {
    using Record = grow_list::detail::HistoryRecord<S, Key, Value>;

    static void construct(ObjectMemory<Record> memory) {
        if constexpr (std::same_as<Held<S, Value>, Value>) {
            ::new (static_cast<void *>(LayoutAccess::address(memory)))
                Record{grow_list::detail::ZeroPlain<Key>{}, grow_list::detail::ZeroPlain<Value>{}};
        } else {
            ::new (static_cast<void *>(LayoutAccess::address(memory)))
                Record{grow_list::detail::ZeroPlain<Key>{}, {}};
        }
    }

    static void clone(ObjectMemory<Record> memory, const Record &source) {
        construct(memory);
        LayoutAccess::clone_field(LayoutAccess::address(memory)->key, source.key);
        LayoutAccess::clone_field(LayoutAccess::address(memory)->value, source.value);
    }
};
} // namespace gyldan::store

namespace gyldan::grow_list {
template <class S, class Key, class Value> class Located {
    using Record = detail::HistoryRecord<S, Key, Value>;
    using Context = std::variant<const typename S::transaction *, const typename S::published *>;
    ListIndex index_;
    const Record *record_;
    Context context_;

    void validate() const {
        std::visit([](const auto *tx) { static_cast<void>(tx->number()); }, context_);
    }

  public:
    Located(ListIndex index, const Record *record, Context context)
        : index_(index), record_(record), context_(context) {
        if (record_ == nullptr) {
            throw base::Damaged(base::Damage::inconsistent);
        }
    }

    ListIndex index() const {
        validate();
        return index_;
    }

    const Key &key() const {
        validate();
        return record_->key;
    }

    store::ReadValue<S, Value> value() const {
        return std::visit(
            [&](const auto *tx) -> store::ReadValue<S, Value> {
                static_cast<void>(tx->number());
                return store::read_held<S, Value>(*tx, record_->value);
            },
            context_);
    }
};

template <store::CopyingStore S, base::PlainValue Key, store::HeldValue<S> Value,
          class Binding = RadixSlots<S>>
    requires requires(const Key &a, const Key &b) {
        { a < b } -> std::convertible_to<bool>;
    }
class GrowHistory {
    using Record = detail::HistoryRecord<S, Key, Value>;
    using RecordRef = typename S::template fixed_ref<Record>;
    using List = GrowList<S, RecordRef, Binding>;
    static_assert(base::StoreObject<Key> && base::StoreObject<store::Held<S, Value>>);

  public:
    using Ref = typename List::Ref;
    using StoredRef = typename List::StoredRef;
    using Domain = Binding;
    using Location = Located<S, Key, Value>;

    static Ref create(typename S::transaction &tx, typename Binding::Ref domain,
                      BranchWidth width = BranchWidth::standard()) {
        return List::create(tx, domain, width);
    }

    class View : public detail::BorrowedView {
        friend class GrowHistory;
        typename List::View list_;
        using Context =
            std::variant<const typename S::transaction *, const typename S::published *>;
        Context context_;

        template <class Transaction>
        View(const Transaction &tx, Ref ref) : list_(List::view(tx, ref)), context_(&tx) {}

        const Record *record(RecordRef ref) const {
            if (ref.is_null()) {
                throw base::Damaged(base::Damage::inconsistent);
            }
            return std::visit([&](const auto *tx) { return ref.read(*tx); }, context_);
        }

      public:
        ListLength length() const {
            return list_.length();
        }

        BranchWidth shape() const {
            return list_.shape();
        }

        Location at(ListIndex index) const {
            return Location(index, record(list_.at(index)), context_);
        }

        std::optional<Location> latest() const {
            const auto last = list_.last();
            if (!last) {
                return std::nullopt;
            }
            return at(*last);
        }

        std::optional<Location> before(const Key &cutoff) const {
            const auto boundary =
                list_.partition_point([&](RecordRef ref) { return record(ref)->key < cutoff; });
            const auto n = base::NumberAccess::raw(boundary);
            return n == 0 ? std::nullopt : std::optional(at(ListIndex::at(n - 1)));
        }

        std::optional<Location> at_or_before(const Key &cutoff) const {
            const auto boundary =
                list_.partition_point([&](RecordRef ref) { return !(cutoff < record(ref)->key); });
            const auto n = base::NumberAccess::raw(boundary);
            return n == 0 ? std::nullopt : std::optional(at(ListIndex::at(n - 1)));
        }

        template <class Visit> void for_each_key(Visit &&visit) const {
            list_.for_each([&](ListIndex, RecordRef ref) { std::invoke(visit, record(ref)->key); });
        }

        template <class Visit> void for_each(Visit &&visit) const {
            list_.for_each([&](ListIndex index, RecordRef ref) {
                std::invoke(visit, Location(index, record(ref), context_));
            });
        }
    };

    template <class Transaction>
    static View view(const Transaction &tx, Ref ref)
        requires(std::same_as<Transaction, typename S::transaction> ||
                 std::same_as<Transaction, typename S::published>)
    {
        return View(tx, ref);
    }
    template <class Transaction> static View view(const Transaction &&, Ref) = delete;

    static ListIndex append(typename S::transaction &tx, Ref ref, const Key &key,
                            const Value &value) {
        const auto last = view(tx, ref).latest();
        if (last && !(last->key() < key)) {
            throw InvalidListUse(ListFault::key_not_greater);
        }
        auto record = RecordRef::create(tx);
        record.object.slot(&Record::key).store(key);
        record.object.slot(&Record::value).store(value);
        return List::append(tx, ref, record.ref);
    }
};
} // namespace gyldan::grow_list

namespace gyldan::base {
template <class S, class Key, class Value>
struct holds_no_address<grow_list::Located<S, Key, Value>> : std::false_type {};
} // namespace gyldan::base
