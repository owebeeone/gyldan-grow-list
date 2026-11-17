#include <iostream>
#include <array>
#include <cstring>
#include <gyldan/grow_list/grow_history.h>
#include <gyldan/store/plain_store.h>
#include <gyldan/grow_list/testing/model.h>
#include "allocation_probe.h"

namespace gl = gyldan::grow_list;
namespace gs = gyldan::store;
namespace gb = gyldan::base;
template <class List, class Transaction>
concept CanBorrowTemporary =
    requires(typename List::Ref ref) { List::view(std::declval<Transaction>(), ref); };

static void require(bool value) {
    if (!value) {
        throw std::runtime_error("grow-list check failed");
    }
}

template <class Error, class Reason, class Action> void refuses(Reason reason, Action &&action) {
    try {
        action();
    } catch (const Error &error) {
        require(error.fault() == reason);
        return;
    }
    throw std::runtime_error("expected named refusal");
}

template <class S> void basic() {
    using List = gl::GrowList<S, std::uint64_t>;
    using History = gl::GrowHistory<S, std::uint64_t, std::uint64_t>;
    S store;
    auto tx = store.begin();
    auto domain = gl::RadixSlots<S>::create(tx);
    auto list = List::create(tx, domain, gl::BranchWidth::children(2));
    auto history = History::create(tx, domain, gl::BranchWidth::children(4));
    auto empty = List::view(tx, list);
    for (std::uint64_t i = 0; i < 128; ++i) {
        List::append(tx, list, i);
        History::append(tx, history, 2 * i, i);
    }
    require(empty.length().is_zero());
    const auto published = store.publish(std::move(tx));
    auto old = List::view(published, list);
    auto writer = store.begin();
    auto captured = List::view(writer, list);
    for (std::uint64_t i = 128; i < 260; ++i) {
        List::append(writer, list, i);
        History::append(writer, history, 2 * i, i);
    }
    require(gb::NumberAccess::raw(captured.length()) == 128);
    for (std::uint64_t i = 0; i < 128; ++i) {
        require(old.at(gl::ListIndex::at(i)) == i);
        require(captured.at(gl::ListIndex::at(i)) == i);
    }
    auto current = List::view(writer, list);
    for (std::uint64_t cutoff = 0; cutoff <= 260; ++cutoff) {
        require(gb::NumberAccess::raw(
                    current.partition_point([&](auto value) { return value < cutoff; })) == cutoff);
    }
    auto h = History::view(writer, history);
    require(!h.before(0));
    for (std::uint64_t cutoff = 0; cutoff < 520; ++cutoff) {
        const auto found = h.at_or_before(cutoff);
        require(found && found->key() == (cutoff / 2) * 2 && found->value() == cutoff / 2);
    }
    store.abandon(std::move(writer));
    auto retry = store.begin();
    require(gb::NumberAccess::raw(List::append(retry, list, std::uint64_t{128})) == 128);
    History::append(retry, history, std::uint64_t{257}, std::uint64_t{999});
    const auto after = store.publish(std::move(retry));
    require(List::view(after, list).at(gl::ListIndex::at(128)) == 128);
    require(History::view(after, history).latest()->value() == 999);
}

static void failures() {
    using S = gs::TestStore;
    using List = gl::GrowList<S, std::uint64_t>;
    for (const auto initial : std::array<std::uint64_t, 4>{0, 1, 3, 7}) {
        bool saw_success = false;
        for (std::uint64_t failure = 1; failure < 40; ++failure) {
            S store;
            auto tx = store.begin();
            auto domain = gl::RadixSlots<S>::create(tx);
            auto list = List::create(tx, domain, gl::BranchWidth::children(2));
            auto other = List::create(tx, domain);
            for (std::uint64_t at = 0; at < initial; ++at) {
                List::append(tx, list, at);
            }
            const auto snapshot = store.publish(std::move(tx));
            auto writer = store.begin();
            // Ensure this transaction already owns radix paths and has earlier
            // successful work that a failed operation must preserve.
            List::append(writer, other, std::uint64_t{999});
            if (initial != 0) {
                List::append(writer, list, initial);
            }
            const auto expected = initial == 0 ? 0 : initial + 1;
            store.fail_creation(gs::CreationOrdinal::of(failure));
            bool refused = false;
            try {
                List::append(writer, list, expected);
            } catch (const gs::AllocationRefused &error) {
                require(error.fault() == gs::AllocationFault::no_room);
                refused = true;
            }
            store.clear_failure();
            auto current = List::view(writer, list);
            require(gb::NumberAccess::raw(current.length()) == expected + (refused ? 0 : 1));
            for (std::uint64_t at = 0; at < expected; ++at) {
                require(current.at(gl::ListIndex::at(at)) == at);
            }
            require(List::view(writer, other).at(gl::ListIndex::first()) == 999);
            require(gb::NumberAccess::raw(List::view(snapshot, list).length()) == initial);
            if (refused) {
                require(gb::NumberAccess::raw(List::append(writer, list, expected)) == expected);
            }
            const auto after = store.publish(std::move(writer));
            require(List::view(after, list).at(gl::ListIndex::at(expected)) == expected);
            if (!refused) {
                saw_success = true;
                break;
            }
        }
        require(saw_success);
    }
}

struct Record {
    static constexpr auto store_type = gs::ObjectType::named("testval");
    gb::Fixed<gb::WireU64> value{};
};

struct Large {
    std::array<std::uint64_t, 4> words;
};

struct NoDefault {
    std::uint64_t word;
    NoDefault() = delete;

    explicit NoDefault(std::uint64_t n) : word(n) {}
};

static void values_and_contracts() {
    using S = gs::TestStore;
    using Fixed = S::fixed_ref<Record>;
    using Copied = S::ref<Record>;
    using FixedList = gl::GrowList<S, Fixed>;
    using CopiedList = gl::GrowList<S, Copied>;
    using LargeList = gl::GrowList<S, Large>;
    using SmallList = gl::GrowList<S, std::uint8_t>;
    using NoDefaultList = gl::GrowList<S, NoDefault>;
    static_assert(!std::same_as<SmallList::Ref, LargeList::Ref>);
    static_assert(!CanBorrowTemporary<SmallList, S::transaction> &&
                  !CanBorrowTemporary<SmallList, S::published>);
    static_assert(!gb::StoreObject<SmallList::View> &&
                  !gb::StoreObject<typename SmallList::Domain::Location>);
    using History = gl::GrowHistory<S, std::uint64_t, Copied>;
    S store;
    auto tx = store.begin();
    auto domain = gl::RadixSlots<S>::create(tx);
    auto fixed = Fixed::create(tx);
    auto copied = Copied::create(tx, [](Record &r) { r.value = std::uint64_t{7}; });
    auto fixed_list = FixedList::create(tx, domain);
    auto copied_list = CopiedList::create(tx, domain);
    auto large_list = LargeList::create(tx, domain);
    auto small_list = SmallList::create(tx, domain);
    auto unusual = NoDefaultList::create(tx, domain);
    auto history = History::create(tx, domain);
    FixedList::append(tx, fixed_list, fixed.ref);
    FixedList::append(tx, fixed_list, Fixed::null());
    CopiedList::append(tx, copied_list, copied.ref);
    Large large{{1, 2, 3, 4}};
    LargeList::append(tx, large_list, large);
    SmallList::append(tx, small_list, std::uint8_t{0});
    NoDefault value(std::uint64_t{91});
    NoDefaultList::append(tx, unusual, value);
    History::append(tx, history, std::uint64_t{1}, copied.ref);
    const auto before = store.publish(std::move(tx));
    require(FixedList::view(before, fixed_list).at(gl::ListIndex::first()) == fixed.ref);
    require(FixedList::view(before, fixed_list).at(gl::ListIndex::at(1)).is_null());
    require(std::memcmp(&LargeList::view(before, large_list).at(gl::ListIndex::first()), &large,
                        sizeof(large)) == 0);
    require(SmallList::view(before, small_list).at(gl::ListIndex::first()) == 0);
    require(NoDefaultList::view(before, unusual).at(gl::ListIndex::first()).word == 91);
    auto writer = store.begin();
    copied.ref.write(writer).slot(&Record::value).store(gb::Fixed<gb::WireU64>(std::uint64_t{8}));
    require(CopiedList::view(writer, copied_list)
                .at(gl::ListIndex::first())
                .read(writer)
                .value.value() == 8);
    require(CopiedList::view(before, copied_list)
                .at(gl::ListIndex::first())
                .read(before)
                .value.value() == 7);
    require(History::view(writer, history).latest()->value().read(writer).value.value() == 8);
    refuses<gl::InvalidListUse>(gl::ListFault::key_not_greater, [&] {
        History::append(writer, history, std::uint64_t{1}, copied.ref);
    });
    History::append(writer, history, std::uint64_t{2}, Copied::null());
    require(History::view(writer, history).latest()->value().is_null());
    refuses<gl::InvalidListUse>(gl::ListFault::index_past_length, [&] {
        SmallList::view(writer, small_list).at(gl::ListIndex::at(1));
    });
    refuses<gs::InvalidReference>(gs::ReferenceFault::null_reference,
                                  [&] { SmallList::view(writer, SmallList::Ref::null()); });
    SmallList::view(writer, small_list).for_each([&](auto, auto) {
        refuses<gl::InvalidListUse>(gl::ListFault::reentrant_append, [&] {
            SmallList::append(writer, small_list, std::uint8_t{1});
        });
    });

    struct CallbackStop {};

    bool stopped = false;
    try {
        SmallList::view(writer, small_list).for_each([](auto, auto) { throw CallbackStop{}; });
    } catch (const CallbackStop &) {
        stopped = true;
    }
    require(stopped);
    SmallList::append(writer, small_list, std::uint8_t{1});
    refuses<gl::InvalidListUse>(gl::ListFault::impossible_shape,
                                [] { static_cast<void>(gl::BranchWidth::children(3)); });
    refuses<gl::InvalidListUse>(gl::ListFault::empty_length,
                                [] { static_cast<void>(gl::ListLength::zero().last()); });
    S foreign;
    auto foreign_tx = foreign.begin();
    auto foreign_value = Fixed::create(foreign_tx);
    refuses<gs::InvalidReference>(gs::ReferenceFault::wrong_transaction, [&] {
        FixedList::append(writer, fixed_list, foreign_value.ref);
    });
    require(gb::NumberAccess::raw(FixedList::view(writer, fixed_list).length()) == 2);
    auto closed = SmallList::view(writer, small_list);
    static_cast<void>(store.publish(std::move(writer)));
    refuses<gs::InvalidTransaction>(gs::TransactionFault::not_open,
                                    [&] { static_cast<void>(closed.length()); });
}

static void radix_batch() {
    using S = gs::TestStore;
    using Map = gyldan::radix_map::RadixMap<S, gl::SlotId, std::uint64_t>;
    S store;
    auto tx = store.begin();
    auto root = Map::set(tx, Map::empty(), gl::SlotId::at(0), std::uint64_t{10});
    root = Map::set(tx, root, gl::SlotId::at(64), std::uint64_t{20});
    const auto snapshot = store.publish(std::move(tx));
    const auto old = root;
    auto writer = store.begin();
    root = Map::set(writer, root, gl::SlotId::at(0), std::uint64_t{11});
    {
        typename Map::Batch dropped(writer, root);
        dropped.set(gl::SlotId::at(0), std::uint64_t{30});
        dropped.set(gl::SlotId::at(64), std::uint64_t{40});
        dropped.set(gl::SlotId::at(4096), std::uint64_t{50});
    }
    require(Map::find(writer, root, gl::SlotId::at(0)) == 11);
    require(Map::find(writer, root, gl::SlotId::at(64)) == 20);
    require(!Map::find(writer, root, gl::SlotId::at(4096)));
    typename Map::Batch batch(writer, root);
    batch.set(gl::SlotId::at(0), std::uint64_t{30});
    batch.set(gl::SlotId::at(64), std::uint64_t{40});
    batch.set(gl::SlotId::at(4096), std::uint64_t{50});
    root = std::move(batch).commit();
    require(Map::find(writer, root, gl::SlotId::at(0)) == 30);
    require(Map::find(writer, root, gl::SlotId::at(64)) == 40);
    require(Map::find(writer, root, gl::SlotId::at(4096)) == 50);
    require(Map::find(snapshot, old, gl::SlotId::at(0)) == 10);
}

static void metadata_failures_and_reads() {
    using S = gs::TestStore;
    using List = gl::GrowList<S, std::uint64_t>;
    bool succeeded = false;
    for (std::uint64_t failure = 1; failure < 200; ++failure) {
        S store;
        auto tx = store.begin();
        auto domain = gl::RadixSlots<S>::create(tx);
        auto ref = List::create(tx, domain, gl::BranchWidth::children(2));
        for (std::uint64_t at = 0; at < 7; ++at) {
            List::append(tx, ref, at);
        }
        const auto before = store.publish(std::move(tx));
        auto writer = store.begin();
        List::append(writer, ref, std::uint64_t{7});
        begin_allocation_probe(gs::CreationOrdinal::of(failure));
        bool refused = false;
        try {
            List::append(writer, ref, std::uint64_t{8});
        } catch (const std::bad_alloc &) {
            refused = true;
        } catch (const gs::AllocationRefused &error) {
            require(error.fault() == gs::AllocationFault::no_room);
            refused = true;
        }
        static_cast<void>(end_allocation_probe());
        auto current = List::view(writer, ref);
        require(gb::NumberAccess::raw(current.length()) == (refused ? 8 : 9));
        for (std::uint64_t at = 0; at < 8; ++at) {
            require(current.at(gl::ListIndex::at(at)) == at);
        }
        require(gb::NumberAccess::raw(List::view(before, ref).length()) == 7);
        if (refused) {
            List::append(writer, ref, std::uint64_t{8});
        }
        const auto snapshot = store.publish(std::move(writer));
        auto view = List::view(snapshot, ref);
        begin_allocation_probe();
        std::uint64_t sum = 0;
        view.for_each([&](auto, auto value) { sum += value; });
        const auto boundary = view.partition_point([](auto value) { return value < 4; });
        const auto allocations = end_allocation_probe();
        require(sum == 36 && gb::NumberAccess::raw(boundary) == 4 &&
                gb::NumberAccess::raw(allocations) == 0);
        if (!refused) {
            succeeded = true;
            break;
        }
    }
    require(succeeded);
}

static void history_failures() {
    using S = gs::TestStore;
    using History = gl::GrowHistory<S, std::uint64_t, std::uint64_t>;
    bool succeeded = false;
    for (std::uint64_t failure = 1; failure < 60; ++failure) {
        S store;
        auto tx = store.begin();
        auto domain = History::Domain::create(tx);
        auto history = History::create(tx, domain, gl::BranchWidth::children(2));
        for (std::uint64_t key = 1; key <= 5; key += 2) {
            History::append(tx, history, key, key);
        }
        const auto before = store.publish(std::move(tx));
        auto writer = store.begin();
        History::append(writer, history, std::uint64_t{7}, std::uint64_t{7});
        store.fail_creation(gs::CreationOrdinal::of(failure));
        bool failed = false;
        try {
            History::append(writer, history, std::uint64_t{9}, std::uint64_t{9});
        } catch (const gs::AllocationRefused &error) {
            require(error.fault() == gs::AllocationFault::no_room);
            failed = true;
        }
        store.clear_failure();
        require(History::view(writer, history).latest()->key() == (failed ? 7 : 9));
        require(History::view(before, history).latest()->key() == 5);
        if (failed) {
            History::append(writer, history, std::uint64_t{8}, std::uint64_t{8});
        }
        const auto after = store.publish(std::move(writer));
        auto view = History::view(after, history);
        begin_allocation_probe();
        auto latest = view.latest();
        auto predecessor = view.before(std::uint64_t{8});
        std::uint64_t count = 0;
        view.for_each_key([&](auto) { ++count; });
        const auto allocations = end_allocation_probe();
        require(latest && predecessor && predecessor->key() == 7 && count == 5 &&
                gb::NumberAccess::raw(allocations) == 0);
        if (!failed) {
            succeeded = true;
            break;
        }
    }
    require(succeeded);
}

using FacadeList = gl::GrowList<gs::TestStore, std::uint64_t>;

struct Owner {
    static constexpr auto store_type = gs::ObjectType::named("gowner");
    FacadeList::StoredRef list;
};

namespace gyldan::store {
template <>
struct ObjectLayout<::Owner, TestStore> : MemberLayout<::Owner, TestStore, &::Owner::list> {};
} // namespace gyldan::store

static void stored_facades_and_immutable_branches() {
    using S = gs::TestStore;
    using List = FacadeList;
    using OwnerRef = S::fixed_ref<Owner>;
    static_assert(sizeof(List::StoredRef) == 8);
    static_assert(!gb::PlainValue<List::Ref> || !gb::StoreObject<List::Ref>);
    static_assert(!std::is_copy_assignable_v<List::StoredRef>);
    S store;
    auto tx = store.begin();
    auto domain = List::Domain::create(tx);
    auto list = List::create(tx, domain, gl::BranchWidth::children(2));
    auto owner = OwnerRef::create(tx);
    require(owner.ref.read(tx)->list.load(tx).is_null());
    auto assignment = List::StoredRef::prepare_assign(owner.object.slot(&Owner::list), list);
    std::move(assignment).install();
    for (std::uint64_t at = 0; at < 16; ++at) {
        List::append(tx, list, at);
    }
    const auto before = store.publish(std::move(tx));
    const auto saved = store.image();
    auto writer = store.begin();
    const auto head_copies =
        gb::NumberAccess::raw(store.counts(gs::ObjectType::named("ghead")).first_copies);
    const auto domain_copies =
        gb::NumberAccess::raw(store.counts(gs::ObjectType::named("gslots")).first_copies);
    for (std::uint64_t at = 16; at < 64; ++at) {
        List::append(writer, list, at);
    }
    require(gb::NumberAccess::raw(store.counts(gs::ObjectType::named("ghead")).first_copies) -
                head_copies ==
            1);
    require(gb::NumberAccess::raw(store.counts(gs::ObjectType::named("gslots")).first_copies) -
                domain_copies ==
            1);
    const auto current = store.image();
    for (const auto &image : saved) {
        if (image.bytes.size() < sizeof(gl::detail::BranchHeader)) {
            continue;
        }
        gb::Fixed<gb::WireU64> kind;
        std::memcpy(&kind, image.bytes.data(), sizeof(kind));
        if (kind.value() != gl::detail::branch_kind) {
            continue;
        }
        const auto found = std::find_if(current.begin(), current.end(), [&](const auto &item) {
            return item.position == image.position;
        });
        require(found != current.end() && found->bytes == image.bytes);
    }
    auto clone = OwnerRef::copy(writer, *owner.ref.read(before));
    auto loaded = clone.ref.read(writer)->list.load(writer);
    require(loaded == list && gb::NumberAccess::raw(List::view(writer, loaded).length()) == 64);
    clone.object.with_object([&](Owner &object) { object.list.clear(writer); });
    require(clone.ref.read(writer)->list.load(writer).is_null());
    require(owner.ref.read(before)->list.load(before) == list);
}

static void widths_and_large_growth() {
    using S = gs::PlainStore;
    using List = gl::GrowList<S, std::uint64_t>;
    for (const auto width : std::array<std::uint64_t, 8>{2, 4, 8, 16, 32, 64, 128, 256}) {
        S store;
        auto tx = store.begin();
        auto domain = List::Domain::create(tx);
        auto ref = List::create(tx, domain, gl::BranchWidth::children(width));
        for (std::uint64_t at = 0; at < width; ++at) {
            List::append(tx, ref, at);
        }
        auto captured = List::view(tx, ref);
        const auto count = width * width + 3;
        for (auto at = width; at < count; ++at) {
            List::append(tx, ref, at);
        }
        require(gb::NumberAccess::raw(captured.length()) == width);
        require(captured.at(gl::ListIndex::at(width - 1)) == width - 1);
        const auto snapshot = store.publish(std::move(tx));
        auto view = List::view(snapshot, ref);
        for (const auto at : std::array<std::uint64_t, 6>{0, width - 1, width, width * width - 1,
                                                          width * width, count - 1}) {
            require(view.at(gl::ListIndex::at(at)) == at);
            require(gb::NumberAccess::raw(
                        view.partition_point([&](auto value) { return value < at; })) == at);
        }
        require(gb::NumberAccess::raw(view.partition_point([](auto) { return true; })) == count);
    }
}

static void damaged_branches() {
    using S = gs::TestStore;
    using List = gl::GrowList<S, std::uint64_t>;
    for (unsigned corruption = 0; corruption < 4; ++corruption) {
        S store;
        auto tx = store.begin();
        auto domain = List::Domain::create(tx);
        const auto first_branch = gl::SlotId::at(domain.read(tx).next.value());
        auto ref = List::create(tx, domain, gl::BranchWidth::children(2));
        for (std::uint64_t at = 0; at < 4; ++at) {
            List::append(tx, ref, at);
        }
        auto slot = List::Domain::find(tx, domain, first_branch);
        require(slot.has_value());
        if (corruption == 3) {
            auto short_node = S::fixed_ref<std::byte>::allocate(tx, gb::ByteCount::bytes(8),
                                                                gb::Alignment::word());
            typename List::Domain::Edit edit(tx, domain);
            edit.set(first_branch, gl::detail::Slot<S>::allocation(short_node.ref));
            std::move(edit).commit();
        } else {
            slot->target.write_bytes(tx).with_bytes([&](auto bytes) {
                gl::detail::BranchHeader header;
                std::memcpy(&header, bytes.data(), sizeof(header));
                if (corruption == 0) {
                    header.kind = std::uint64_t{0};
                } else if (corruption == 1) {
                    header.width = std::uint64_t{4};
                } else {
                    header.first_index = std::uint64_t{999};
                }
                std::memcpy(bytes.data(), &header, sizeof(header));
            });
        }
        bool refused = false;
        try {
            static_cast<void>(List::view(tx, ref).at(gl::ListIndex::first()));
        } catch (const gb::Damaged &error) {
            require(error.reason() ==
                    (corruption == 0 ? gb::Damage::unknown_kind : gb::Damage::inconsistent));
            refused = true;
        }
        require(refused);
    }
}

static void constant_latest() {
    using S = gs::TestStore;
    using List = gl::GrowList<S, std::uint64_t>;
    S store;
    auto tx = store.begin();
    auto domain = List::Domain::create(tx);
    auto small = List::create(tx, domain);
    auto growing = List::create(tx, domain, gl::BranchWidth::children(2));
    List::append(tx, small, std::uint64_t{999});
    std::uint64_t head_reads = 0;
    for (std::uint64_t at = 0; at <= 4096; ++at) {
        List::append(tx, growing, at);
        if (at != 0 && at != 64 && at != 4096) {
            continue;
        }
        const auto radix_before =
            gb::NumberAccess::raw(store.counts(gs::ObjectType::named("radix")).reads);
        const auto heads_before =
            gb::NumberAccess::raw(store.counts(gs::ObjectType::named("ghead")).reads);
        const auto domains_before =
            gb::NumberAccess::raw(store.counts(gs::ObjectType::named("gslots")).reads);
        const auto large = List::view(tx, growing);
        require(large.at(*large.last()) == at);
        const auto recent = List::view(tx, small);
        require(recent.at(*recent.last()) == 999);
        const auto heads =
            gb::NumberAccess::raw(store.counts(gs::ObjectType::named("ghead")).reads) -
            heads_before;
        require(gb::NumberAccess::raw(store.counts(gs::ObjectType::named("radix")).reads) -
                    radix_before ==
                2);
        require(gb::NumberAccess::raw(store.counts(gs::ObjectType::named("gslots")).reads) ==
                domains_before);
        if (at == 0) {
            head_reads = heads;
        } else {
            require(heads == head_reads);
        }
    }
}

template <class Width> void radix_batch_width() {
    using S = gs::TestStore;
    using Map = gyldan::radix_map::RadixMap<S, gl::SlotId, std::uint64_t, Width>;
    S store;
    auto tx = store.begin();
    typename Map::Batch batch(tx, Map::empty());
    const std::array<std::uint64_t, 5> keys{0, 1, 64, std::uint64_t{1} << 63,
                                            std::numeric_limits<std::uint64_t>::max()};
    for (auto key : keys) {
        batch.set(gl::SlotId::at(key), key);
    }
    batch.set(gl::SlotId::at(1), std::uint64_t{99});
    auto root = std::move(batch).commit();
    for (auto key : keys) {
        require(Map::find(tx, root, gl::SlotId::at(key)) == (key == 1 ? 99 : key));
    }
    refuses<gyldan::radix_map::InvalidBatchUse>(
        gyldan::radix_map::BatchFault::already_committed,
        [&] { batch.set(gl::SlotId::at(2), std::uint64_t{2}); });
}

struct RadixWidth128 {
    static constexpr auto value = gyldan::radix_map::NodeWidth::entries(128);
};

int main() {
    install_probe_termination_diagnostics();
    try {
        basic<gs::PlainStore>();
        basic<gs::TestStore>();
        failures();
        values_and_contracts();
        radix_batch();
        std::cout << "basic, object failures, values and radix batch passed\n";
        metadata_failures_and_reads();
        history_failures();
        stored_facades_and_immutable_branches();
        damaged_branches();
        constant_latest();
        radix_batch_width<gyldan::radix_map::Width2>();
        radix_batch_width<RadixWidth128>();
        std::cout << "metadata failures and allocation-free reads passed\n";
        gl::model_test::ListAgainstModel<gs::BasicWorld<gs::PlainStore>>::run();
        std::cout << "plain list model passed\n";
        gl::model_test::ListAgainstModel<gs::BasicWorld<gs::TestStore>>::run();
        std::cout << "checked list model passed\n";
        gl::model_test::HistoryAgainstModel<gs::BasicWorld<gs::PlainStore>>::run();
        gl::model_test::HistoryAgainstModel<gs::BasicWorld<gs::TestStore>>::run();
        widths_and_large_growth();
        std::cout
            << "list/history snapshots, captured views, partition boundaries and rollback passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
