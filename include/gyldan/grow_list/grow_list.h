#pragma once
#include <algorithm>
#include <bit>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <variant>
#include <vector>
#include <gyldan/grow_list/radix_slots.h>

namespace gyldan::grow_list {
template <store::CopyingStore S, store::HeldValue<S> Entry, class Binding> class GrowList;
}

namespace gyldan::grow_list::detail {
struct BorrowedView {};

template <class S, class Binding, class Entry> struct Head {
    static constexpr auto store_type = store::ObjectType::named("ghead");
    typename Binding::StoredRef domain;
    Word entry_size{}, width{}, length{}, root{}, level{}, tail{};
    typename Binding::StoredLocation newest;
};

template <class S, class Entry> struct Payload {
    static constexpr auto store_type = store::ObjectType::named("gvalue");
    store::Held<S, Entry> entry;
};

template <class T> struct ZeroPlain {
    operator T() const {
        return std::bit_cast<T>(std::array<std::byte, sizeof(T)>{});
    }
};
template <class S, class Head> class ListRef;

template <class S, class Head> class StoredListRef {
    friend struct store::LayoutAccess;
    typename S::template stored_ref<Head> value_;

    void clone_word(const StoredListRef &source) noexcept {
        store::LayoutAccess::clone_field(value_, source.value_);
    }

  public:
    StoredListRef() = default;
    StoredListRef(const StoredListRef &) = delete;
    StoredListRef &operator=(const StoredListRef &) = delete;

    template <class View> ListRef<S, Head> load(const View &view) const {
        return ListRef<S, Head>(value_.load(view));
    }

    void store(typename S::transaction &tx, ListRef<S, Head> ref) {
        value_.store(tx, ref.raw());
    }

    void clear(typename S::transaction &tx) {
        value_.clear(tx);
    }

    static auto prepare_assign(store::FieldSlot<S, StoredListRef> holder, ListRef<S, Head> ref) {
        return holder.member(&StoredListRef::value_).prepare(ref.raw());
    }
};

template <class S, class Head> class ListRef {
    template <store::CopyingStore A, store::HeldValue<A> E, class B>
    friend class grow_list::GrowList;
    friend class StoredListRef<S, Head>;
    typename S::template ref<Head> value_;

    explicit ListRef(typename S::template ref<Head> value) : value_(std::move(value)) {}

    const auto &raw() const noexcept {
        return value_;
    }

  public:
    ListRef() = default;

    static ListRef null() {
        return {};
    }

    bool is_null() const noexcept {
        return value_.is_null();
    }

    friend bool operator==(const ListRef &, const ListRef &) = default;
};

struct BranchHeader {
    Word kind{}, level{}, first_entry{}, first_index{}, width{};
};

inline constexpr std::uint64_t branch_kind = 0x67726f7762723031ULL;

struct BranchView {
    BranchHeader header;
    std::span<const std::byte> bytes;

    SlotId child(store::ElementIndex index) const {
        const auto at = base::NumberAccess::raw(index);
        if (at >= header.width.value()) {
            throw base::Damaged(base::Damage::invalid_value);
        }
        Word word;
        std::memcpy(&word, bytes.data() + sizeof(BranchHeader) + at * sizeof(Word), sizeof(Word));
        if (word.value() == 0) {
            throw base::Damaged(base::Damage::inconsistent);
        }
        return SlotId::at(word.value());
    }
};
} // namespace gyldan::grow_list::detail

namespace gyldan::store {
template <class S, class Binding, class Entry>
struct ObjectLayout<grow_list::detail::Head<S, Binding, Entry>, S>
    : MemberLayout<grow_list::detail::Head<S, Binding, Entry>, S,
                   &grow_list::detail::Head<S, Binding, Entry>::domain,
                   &grow_list::detail::Head<S, Binding, Entry>::entry_size,
                   &grow_list::detail::Head<S, Binding, Entry>::width,
                   &grow_list::detail::Head<S, Binding, Entry>::length,
                   &grow_list::detail::Head<S, Binding, Entry>::root,
                   &grow_list::detail::Head<S, Binding, Entry>::level,
                   &grow_list::detail::Head<S, Binding, Entry>::tail,
                   &grow_list::detail::Head<S, Binding, Entry>::newest> {};

template <class S, class Entry> struct ObjectLayout<grow_list::detail::Payload<S, Entry>, S> {
    using P = grow_list::detail::Payload<S, Entry>;

    static void construct(ObjectMemory<P> memory) {
        if constexpr (std::same_as<Held<S, Entry>, Entry>) {
            ::new (static_cast<void *>(LayoutAccess::address(memory)))
                P{grow_list::detail::ZeroPlain<Entry>{}};
        } else {
            std::construct_at(LayoutAccess::address(memory));
        }
    }

    static void clone(ObjectMemory<P> memory, const P &source) {
        construct(memory);
        LayoutAccess::clone_field(LayoutAccess::address(memory)->entry, source.entry);
    }
};
} // namespace gyldan::store

namespace gyldan::base {
template <class S, class Head>
struct holds_no_address<grow_list::detail::ListRef<S, Head>> : std::false_type {};

template <class T>
    requires std::is_base_of_v<grow_list::detail::BorrowedView, T>
struct holds_no_address<T> : std::false_type {};
} // namespace gyldan::base

namespace gyldan::grow_list {
template <store::CopyingStore S, store::HeldValue<S> Entry, class Binding = RadixSlots<S>>
class GrowList {
    using Head = detail::Head<S, Binding, Entry>;
    using Payload = detail::Payload<S, Entry>;
    using PayloadRef = typename S::template fixed_ref<Payload>;
    using Slot = typename Binding::Value;
    static constexpr bool inline_entry =
        std::same_as<store::Held<S, Entry>, Entry> && sizeof(Entry) <= sizeof(detail::InlineBytes);
    static_assert(base::StoreObject<store::Held<S, Entry>> && alignof(store::Held<S, Entry>) <= 8);

  public:
    using Ref = detail::ListRef<S, Head>;
    using StoredRef = detail::StoredListRef<S, Head>;
    using Domain = Binding;

  private:
    struct ReadGuard {
        const void *owner;
        Ref ref;
        const ReadGuard *previous;
        static inline thread_local const ReadGuard *active = nullptr;

        ReadGuard(const void *store_owner, Ref value)
            : owner(store_owner), ref(value), previous(active) {
            active = this;
        }

        ~ReadGuard() {
            active = previous;
        }

        static bool contains(const void *store_owner, Ref value) {
            for (auto *at = active; at != nullptr; at = at->previous) {
                if (at->owner == store_owner && at->ref == value) {
                    return true;
                }
            }
            return false;
        }
    };

    static std::uint64_t raw(auto value) noexcept {
        return base::NumberAccess::raw(value);
    }

    static unsigned bits(BranchWidth width) noexcept {
        return static_cast<unsigned>(std::countr_zero(raw(width)));
    }

    static bool holds(BranchWidth width, std::uint64_t level, std::uint64_t index) noexcept {
        const auto used = level * bits(width);
        return used >= 64 || (index >> used) == 0;
    }

    static void validate(const Head &head) {
        const auto width = head.width.value();
        if (width < 2 || width > 256 || !std::has_single_bit(width)) {
            throw base::Damaged(base::Damage::invalid_value);
        }
        if (head.entry_size.value() != sizeof(store::Held<S, Entry>)) {
            throw base::Damaged(base::Damage::inconsistent);
        }
        const auto level = head.level.value();
        const auto digit_bits = static_cast<std::uint64_t>(std::countr_zero(width));
        if (level > (64 + digit_bits - 1) / digit_bits) {
            throw base::Damaged(base::Damage::invalid_value);
        }
        if (head.length.value() == 0) {
            if (level != 0 || head.root.value() != 0 || head.tail.value() != 0) {
                throw base::Damaged(base::Damage::inconsistent);
            }
        } else if (level == 0 || head.root.value() == 0 || head.tail.value() == 0 ||
                   !holds(BranchWidth::children(width), level, head.length.value() - 1)) {
            throw base::Damaged(base::Damage::inconsistent);
        }
    }

    static detail::BranchView branch(const auto &view, const Slot &slot, BranchWidth width,
                                     std::uint64_t level) {
        if (slot.kind != detail::SlotKind::allocation || slot.target.is_null()) {
            throw base::Damaged(base::Damage::inconsistent);
        }
        auto bytes = slot.target.read_bytes(view);
        if (bytes.size() != sizeof(detail::BranchHeader) + raw(width) * sizeof(detail::Word)) {
            throw base::Damaged(base::Damage::inconsistent);
        }
        detail::BranchHeader header;
        std::memcpy(&header, bytes.data(), sizeof(header));
        if (header.kind.value() != detail::branch_kind) {
            throw base::Damaged(base::Damage::unknown_kind);
        }
        if (header.width.value() != raw(width) || header.level.value() != level ||
            header.first_entry.value() == 0) {
            throw base::Damaged(base::Damage::inconsistent);
        }
        return {header, bytes};
    }

    static Slot required(const auto &view, typename Binding::Ref domain, SlotId id) {
        auto slot = Binding::find(view, domain, id);
        if (!slot) {
            throw base::Damaged(base::Damage::inconsistent);
        }
        return *slot;
    }

    static store::ReadValue<S, Entry> value(const auto &view, const Slot &slot) {
        static_cast<void>(view);
        if constexpr (inline_entry) {
            if (slot.kind != detail::SlotKind::inline_value || slot.data == nullptr) {
                throw base::Damaged(base::Damage::inconsistent);
            }
            return *std::launder(reinterpret_cast<const Entry *>(slot.data));
        } else {
            if (slot.kind != detail::SlotKind::allocation || slot.target.is_null()) {
                throw base::Damaged(base::Damage::inconsistent);
            }
            const auto *payload = slot.target.template as<Payload>().read(view);
            return store::read_held<S, Entry>(view, payload->entry);
        }
    }

  public:
    static Ref create(typename S::transaction &tx, typename Binding::Ref domain,
                      BranchWidth width = BranchWidth::standard()) {
        // Validate the domain before creating an independently owned list head.
        static_cast<void>(Binding::find(tx, domain, SlotId::none()));
        using HeadRef = typename S::template ref<Head>;
        auto created = HeadRef::create(tx, [&](Head &head) {
            head.domain.store(tx, domain);
            head.entry_size = std::uint64_t{sizeof(store::Held<S, Entry>)};
            head.width = raw(width);
        });
        return Ref(created.ref);
    }

    class View : public detail::BorrowedView {
        friend class GrowList;
        using Context =
            std::variant<const typename S::transaction *, const typename S::published *>;
        Context context_;
        Ref ref_;
        typename Binding::Ref domain_;
        ListLength length_;
        BranchWidth width_;
        SlotId root_;
        std::uint64_t level_;
        SlotId tail_;
        typename Binding::Location newest_;

        template <class Transaction>
        View(const Transaction &tx, Ref ref)
            : context_(&tx), ref_(ref), domain_(ref.raw().read(tx).domain.load(tx)),
              length_(ListLength::entries(ref.raw().read(tx).length.value())),
              width_(BranchWidth::standard()), root_(SlotId::none()), level_(0),
              tail_(SlotId::none()), newest_(ref.raw().read(tx).newest.load(tx)) {
            if (domain_.is_null()) {
                throw base::Damaged(base::Damage::inconsistent);
            }
            const auto &head = ref.raw().read(tx);
            validate(head);
            width_ = BranchWidth::children(head.width.value());
            root_ = SlotId::at(head.root.value());
            level_ = head.level.value();
            tail_ = SlotId::at(head.tail.value());
        }

        decltype(auto) context(auto &&operation) const {
            return std::visit(
                [&](const auto *view) -> decltype(auto) {
                    static_cast<void>(view->number());
                    return operation(*view);
                },
                context_);
        }

        SlotId locate(const auto &tx, ListIndex index) const {
            if (!length_.holds(index)) {
                throw InvalidListUse(ListFault::index_past_length);
            }
            if (index == length_.last()) {
                return tail_;
            }
            auto id = root_;
            std::uint64_t start = 0;
            for (auto level = level_; level != 0; --level) {
                const auto node = branch(tx, required(tx, domain_, id), width_, level);
                if (node.header.first_index.value() != start) {
                    throw base::Damaged(base::Damage::inconsistent);
                }
                const auto digit = (raw(index) >> ((level - 1) * bits(width_))) & (raw(width_) - 1);
                id = node.child(store::ElementIndex::of(digit));
                start += digit * (std::uint64_t{1} << ((level - 1) * bits(width_)));
            }
            return id;
        }

      public:
        ListLength length() const {
            return context([&](const auto &) { return length_; });
        }

        BranchWidth shape() const {
            return context([&](const auto &) { return width_; });
        }

        store::ReadValue<S, Entry> at(ListIndex index) const {
            return context([&](const auto &tx) -> store::ReadValue<S, Entry> {
                if (!length_.holds(index)) {
                    throw InvalidListUse(ListFault::index_past_length);
                }
                if (index == length_.last()) {
                    return value(tx, Binding::read_at(tx, newest_));
                }
                return value(tx, required(tx, domain_, locate(tx, index)));
            });
        }

        std::optional<ListIndex> last() const {
            return context([&](const auto &) -> std::optional<ListIndex> {
                return length_.is_zero() ? std::nullopt : std::optional(length_.last());
            });
        }

        template <class Visit> void for_each(Visit &&visit) const {
            context([&](const auto &tx) {
                ReadGuard guard(std::addressof(tx.owner()), ref_);
                for (auto index : length_) {
                    std::invoke(visit, index, at(index));
                }
            });
        }

        template <class Meets> ListIndex partition_point(Meets &&meets) const {
            return context([&](const auto &tx) {
                ReadGuard guard(std::addressof(tx.owner()), ref_);
                if (length_.is_zero()) {
                    return ListIndex::first();
                }
                auto id = root_;
                std::uint64_t start = 0;
                const auto count = raw(length_);
                for (auto level = level_; level != 0; --level) {
                    const auto node = branch(tx, required(tx, domain_, id), width_, level);
                    if (node.header.first_index.value() != start) {
                        throw base::Damaged(base::Damage::inconsistent);
                    }
                    const auto span = std::uint64_t{1} << ((level - 1) * bits(width_));
                    const auto available = std::min(raw(width_), (count - 1 - start) / span + 1);
                    std::uint64_t low = 0;
                    auto high = available;
                    while (low < high) {
                        const auto mid = low + (high - low) / 2;
                        const auto child = node.child(store::ElementIndex::of(mid));
                        auto first = child;
                        if (level != 1) {
                            const auto sub =
                                branch(tx, required(tx, domain_, child), width_, level - 1);
                            if (sub.header.first_index.value() != start + mid * span) {
                                throw base::Damaged(base::Damage::inconsistent);
                            }
                            first = SlotId::at(sub.header.first_entry.value());
                        }
                        if (std::invoke(meets, value(tx, required(tx, domain_, first)))) {
                            low = mid + 1;
                        } else {
                            high = mid;
                        }
                    }
                    if (level == 1) {
                        return ListIndex::at(start + low);
                    }
                    if (low == 0) {
                        return ListIndex::at(start);
                    }
                    const auto selected = low - 1;
                    start += selected * span;
                    id = node.child(store::ElementIndex::of(selected));
                }
                throw base::Damaged(base::Damage::inconsistent);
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

    static ListIndex append(typename S::transaction &tx, Ref ref, const Entry &entry) {
        static_cast<void>(tx.number());
        if (ReadGuard::contains(std::addressof(tx.owner()), ref)) {
            throw InvalidListUse(ListFault::reentrant_append);
        }
        const auto &old = ref.raw().read(tx);
        validate(old);
        const auto length = old.length.value();
        if (length == std::numeric_limits<std::uint64_t>::max()) {
            throw InvalidListUse(ListFault::exhausted);
        }
        const auto width = BranchWidth::children(old.width.value());
        auto domain = old.domain.load(tx);
        if (domain.is_null()) {
            throw base::Damaged(base::Damage::inconsistent);
        }
        auto root = SlotId::at(old.root.value());
        auto height = old.level.value();
        auto head = ref.raw().write(tx);
        typename Binding::Edit edit(tx, domain);

        struct PendingBranch {
            std::uint64_t level;
            std::uint64_t first_index;
            SlotId first_entry;
            std::array<detail::Word, 256> children{};
        };

        std::map<SlotId, PendingBranch> pending;
        using Count = typename Binding::ReservationCount;
        auto make_branch = [&](SlotId id, std::uint64_t level, std::uint64_t first_index,
                               SlotId previous) {
            const auto first = raw(edit.reserve(Count::of(raw(width))));
            PendingBranch node{level, first_index, SlotId::none()};
            for (std::uint64_t at = 0; at < raw(width); ++at) {
                node.children[static_cast<std::size_t>(at)] = first + at;
            }
            if (previous != SlotId::none()) {
                node.children[0] = raw(previous);
                const auto prior = edit.find(previous);
                if (!prior) {
                    throw base::Damaged(base::Damage::inconsistent);
                }
                node.first_entry =
                    SlotId::at(branch(tx, *prior, width, level - 1).header.first_entry.value());
            }
            pending.emplace(id, std::move(node));
        };
        if (length == 0) {
            root = edit.reserve(Count::of(1));
            height = 1;
            make_branch(root, height, 0, SlotId::none());
        } else if (!holds(width, height, length)) {
            const auto previous = root;
            root = edit.reserve(Count::of(1));
            make_branch(root, ++height, 0, previous);
        }
        auto id = root;
        for (auto level = height; level != 0; --level) {
            const auto digit = (length >> ((level - 1) * bits(width))) & (raw(width) - 1);
            SlotId child = SlotId::none();
            const auto staged = pending.find(id);
            if (staged != pending.end()) {
                child =
                    SlotId::at(staged->second.children[static_cast<std::size_t>(digit)].value());
            } else {
                const auto existing = edit.find(id);
                if (!existing) {
                    throw base::Damaged(base::Damage::inconsistent);
                }
                const auto node = branch(tx, *existing, width, level);
                const auto used = level * bits(width);
                const auto start = used >= 64 ? 0 : (length >> used) << used;
                if (node.header.first_index.value() != start) {
                    throw base::Damaged(base::Damage::inconsistent);
                }
                child = node.child(store::ElementIndex::of(digit));
            }
            if (level == 1) {
                id = child;
                break;
            }
            if (!edit.find(child) && !pending.contains(child)) {
                const auto span = std::uint64_t{1} << ((level - 1) * bits(width));
                make_branch(child, level - 1, length - length % span, SlotId::none());
            }
            id = child;
        }
        if (edit.find(id)) {
            throw base::Damaged(base::Damage::inconsistent);
        }
        if constexpr (inline_entry) {
            detail::InlineBytes bytes{};
            std::memcpy(bytes.data(), std::addressof(entry), sizeof(Entry));
            edit.set(id, Slot::inline_value(bytes));
        } else {
            auto payload = PayloadRef::create(tx);
            payload.object.slot(&Payload::entry).store(entry);
            edit.set(id, Slot::allocation(payload.ref.template as<std::byte>()));
        }
        for (auto &[identity, node] : pending) {
            if (node.first_entry == SlotId::none()) {
                node.first_entry = id;
            }
            detail::BranchHeader header{detail::Word(detail::branch_kind), detail::Word(node.level),
                                        detail::Word(raw(node.first_entry)),
                                        detail::Word(node.first_index), detail::Word(raw(width))};
            using BytesRef = typename S::template fixed_ref<std::byte>;
            auto allocation = BytesRef::allocate(
                tx, base::ByteCount::bytes(sizeof(header) + raw(width) * sizeof(detail::Word)),
                base::Alignment::word());
            allocation.object.with_bytes([&](auto bytes) {
                std::memcpy(bytes.data(), &header, sizeof(header));
                for (std::size_t at = 0; at < raw(width); ++at) {
                    detail::Word child(node.children[at]);
                    std::memcpy(bytes.data() + sizeof(header) + at * sizeof(child), &child,
                                sizeof(child));
                }
            });
            edit.set(identity, Slot::allocation(allocation.ref));
        }
        auto next_length = head.slot(&Head::length).prepare(detail::Word(length + 1));
        auto next_root = head.slot(&Head::root).prepare(detail::Word(raw(root)));
        auto next_level = head.slot(&Head::level).prepare(detail::Word(height));
        auto next_tail = head.slot(&Head::tail).prepare(detail::Word(raw(id)));
        auto newest =
            Binding::StoredLocation::prepare(head.slot(&Head::newest), edit.prepared_location(id));
        std::move(edit).commit();
        std::move(newest).install();
        std::move(next_root).install();
        std::move(next_level).install();
        std::move(next_tail).install();
        std::move(next_length).install();
        return ListIndex::at(length);
    }
};
} // namespace gyldan::grow_list
