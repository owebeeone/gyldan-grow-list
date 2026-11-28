#pragma once
#include <limits>
#include <map>
#include <tuple>
#include <gyldan/grow_list/detail/slot.h>
#include <gyldan/grow_list/types.h>
#include <gyldan/radix_map/runtime_radix_map.h>

namespace gyldan::grow_list::detail {
template <class S, class Width> struct SlotState {
    using Map = radix_map::MapForWidth<S, SlotId, Slot<S>, Width>;
    static constexpr auto store_type = store::ObjectType::named("gslots");
    typename Map::StoredRoot root;
    Word next{std::uint64_t{1}};
};
} // namespace gyldan::grow_list::detail

namespace gyldan::store {
template <class S, class Width>
struct ObjectLayout<grow_list::detail::SlotState<S, Width>, S>
    : MemberLayout<grow_list::detail::SlotState<S, Width>, S,
                   &grow_list::detail::SlotState<S, Width>::root,
                   &grow_list::detail::SlotState<S, Width>::next> {};
} // namespace gyldan::store

namespace gyldan::grow_list {
// One instance per allocation/ID domain; multiple lists and entry types share
// its radix root. Production owners supply and store its Ref explicitly.
template <store::CopyingStore S, class Width = radix_map::DirectoryWidth> class RadixSlots {
    using State = detail::SlotState<S, Width>;
    using Map = typename State::Map;

  public:
    using Ref = typename S::template ref<State>;
    using StoredRef = typename S::template stored_ref<State>;
    using Value = detail::Slot<S>;
    using Location = typename Map::Location;

    static base::ByteCount allocation_size(radix_map::NodeOptions options)
        requires std::same_as<Width, radix_map::RuntimeWidth>
    {
        return Map::allocation_size(options);
    }

    class StoredLocation {
        friend struct store::LayoutAccess;
        typename S::template stored_fixed_ref<std::byte> leaf_;
        detail::Word slot_{};

        void clone_word(const StoredLocation &source) noexcept {
            store::LayoutAccess::clone_field(leaf_, source.leaf_);
            slot_ = source.slot_;
        }

      public:
        struct Prepared {
            store::PreparedWrite<S, typename S::template stored_fixed_ref<std::byte>> leaf;
            store::PreparedWrite<S, detail::Word> slot;

            void install() && noexcept {
                std::move(leaf).install();
                std::move(slot).install();
            }
        };

        StoredLocation() = default;
        StoredLocation(const StoredLocation &) = delete;
        StoredLocation &operator=(const StoredLocation &) = delete;

        template <class View> Location load(const View &view) const {
            return {leaf_.load(view), store::ElementIndex::of(slot_.value())};
        }

        static Prepared prepare(store::FieldSlot<S, StoredLocation> holder,
                                const Location &location) {
            return {holder.member(&StoredLocation::leaf_).prepare(location.leaf),
                    holder.member(&StoredLocation::slot_)
                        .prepare(detail::Word(base::NumberAccess::raw(location.slot)))};
        }
    };
    using ReservationCount = store::Quantity<struct SlotReservationCountTag>;

    static Ref create(typename S::transaction &tx) {
        return Ref::create(tx, [](State &state) { state.next = std::uint64_t{1}; }).ref;
    }

    template <class View> static auto find(const View &view, Ref domain, SlotId id) {
        const auto &state = domain.read(view);
        return Map::find(view, state.root.load(view), id);
    }

    template <class View> static Value read_at(const View &view, const Location &location) {
        return Map::read_at(view, location);
    }

    class Edit {
        typename S::transaction *tx_;
        store::WriteLease<State, S> owner_;
        typename Map::Batch batch_;
        std::uint64_t next_;

        struct Pending {
            Value value;
            detail::InlineBytes bytes{};
        };

        std::map<SlotId, Pending> pending_;
        typename Map::Root original_;

      public:
        Edit(typename S::transaction &tx, Ref domain)
            : tx_(&tx), owner_(domain.write(tx)), batch_(tx, domain.read(tx).root.load(tx)),
              next_(domain.read(tx).next.value()), original_(domain.read(tx).root.load(tx)) {
            if (next_ == 0) {
                throw base::Damaged(base::Damage::invalid_value);
            }
        }

        Edit(const Edit &) = delete;
        Edit &operator=(const Edit &) = delete;

        SlotId reserve(ReservationCount count) {
            const auto amount = base::NumberAccess::raw(count);
            if (amount == 0 || next_ == 0 ||
                amount > std::numeric_limits<std::uint64_t>::max() - next_) {
                throw InvalidListUse(ListFault::exhausted);
            }
            const auto id = SlotId::at(next_);
            next_ += amount;
            return id;
        }

        auto find(SlotId id) const {
            const auto found = pending_.find(id);
            if (found != pending_.end()) {
                return std::optional<Value>(found->second.value);
            }
            return Map::find(*tx_, original_, id);
        }

        void set(SlotId id, const Value &value) {
            batch_.set(id, value);
            auto [at, inserted] = pending_.try_emplace(id);
            static_cast<void>(inserted);
            at->second.value = value;
            if (value.kind == detail::SlotKind::inline_value) {
                std::memcpy(at->second.bytes.data(), value.data, at->second.bytes.size());
                at->second.value.data = at->second.bytes.data();
            }
        }

        Location prepared_location(SlotId id) const {
            return batch_.prepared_location(id);
        }

        void commit() && {
            auto root =
                Map::StoredRoot::prepare(*tx_, owner_.slot(&State::root), batch_.prepared_root());
            auto next = owner_.slot(&State::next).prepare(detail::Word(next_));
            static_cast<void>(std::move(batch_).commit());
            std::move(std::get<0>(root)).install();
            std::move(std::get<1>(root)).install();
            std::move(next).install();
        }
    };
};
} // namespace gyldan::grow_list
