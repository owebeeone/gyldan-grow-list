#include <cstdint>
#include <iostream>
#include <stdexcept>

#include <gyldan/grow_list/grow_history.h>
#include <gyldan/object_table/testing/world.h>
#include <gyldan/store/plain_store.h>

namespace gl = gyldan::grow_list;
namespace gs = gyldan::store;
using Store = gyldan::object_table::TableStore<gs::PlainStore>;
using Owner = gyldan::object_table::testing::OwnedTable<gs::PlainStore, gs::Checking::checked>;
using List = gl::GrowList<Store, std::uint64_t>;

namespace {
void require(bool condition, const char *message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void refuses_reentrant_append(Store::transaction &tx, List::Ref list) {
    try {
        List::append(tx, list, std::uint64_t{99});
    } catch (const gl::InvalidListUse &failure) {
        require(failure.fault() == gl::ListFault::reentrant_append, "wrong append refusal");
        return;
    }
    throw std::runtime_error("append to the list being traversed was accepted");
}

void publishes_fixed_history_payload() {
    namespace gb = gyldan::base;
    using Bytes = Store::fixed_ref<std::byte>;
    using History = gl::GrowHistory<Store, std::uint64_t, Bytes>;

    Owner owner;
    auto initial = owner.begin();
    const auto history = History::create(initial, History::Domain::create(initial));
    auto payload = Bytes::allocate(initial, gb::ByteCount::bytes(1), gb::Alignment::word());
    payload.object.with_bytes([](auto bytes) { bytes.front() = std::byte{42}; });
    History::append(initial, history, std::uint64_t{1}, payload.ref);
    const auto first = owner.publish(std::move(initial));

    auto writer = owner.begin();
    const auto retained = History::view(first, history).latest();
    require(retained.has_value(), "history did not publish its first record");
    History::append(writer, history, std::uint64_t{2}, retained->value());
    const auto second = owner.publish(std::move(writer));
    const auto record = History::view(second, history).latest();
    require(record && record->key() == 2, "history did not publish its second record");
    const auto bytes = record->value().read_bytes(second);
    require(bytes.size() == 1 && bytes.front() == std::byte{42},
            "history did not publish the prepared fixed-reference slot");
}
} // namespace

int main() {
    try {
        publishes_fixed_history_payload();
        Owner first;
        Owner second;
        auto seed = first.begin();
        const auto read_list = List::create(seed, List::Domain::create(seed));
        List::append(seed, read_list, std::uint64_t{10});
        const auto published = first.publish(std::move(seed));
        const auto view = List::view(published, read_list);
        auto same_writer = first.begin();
        auto other_writer = second.begin();
        const auto other_list = List::create(other_writer, List::Domain::create(other_writer));
        require(read_list == other_list, "fixture must allocate equal store-local list IDs");

        view.for_each([&](auto, auto value) {
            refuses_reentrant_append(same_writer, read_list);
            require(List::append(other_writer, other_list, value) == gl::ListIndex::first(),
                    "cross-store append returned the wrong index");
        });
        require(view.partition_point([&](auto value) {
            refuses_reentrant_append(same_writer, read_list);
            require(List::append(other_writer, other_list, value + 1) == gl::ListIndex::at(1),
                    "cross-store append from partition callback returned the wrong index");
            return true;
        }) == gl::ListIndex::at(1),
                "partition did not advance past the matching entry");

        const auto other_published = second.publish(std::move(other_writer));
        const auto other_view = List::view(other_published, other_list);
        require(other_view.at(gl::ListIndex::first()) == 10 &&
                    other_view.at(gl::ListIndex::at(1)) == 11,
                "cross-store appends did not publish expected entries");
        require(List::append(same_writer, read_list, std::uint64_t{12}) == gl::ListIndex::at(1),
                "callback refusal changed the list or left the guard active");
        first.abandon(std::move(same_writer));
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
