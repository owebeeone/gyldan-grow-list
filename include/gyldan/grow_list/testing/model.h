#pragma once
#include <array>
#include <optional>
#include <stdexcept>
#include <vector>
#include <gyldan/grow_list/grow_history.h>

namespace gyldan::grow_list::model_test {
inline void check(bool value) {
    if (!value) {
        throw std::runtime_error("grow-list exported model mismatch");
    }
}

// Framework-neutral typed worlds: callers can wrap run() in their own typed
// test framework. No checking counters or heap-store administration is required.
template <store::StoreWorld World, class Binding = RadixSlots<typename World::store>>
    requires store::CopyingStore<typename World::store>
struct ListAgainstModel {
    static void run() {
        using S = typename World::store;
        using List = GrowList<S, std::uint64_t, Binding>;
        auto owner = World::make_store();
        auto &store = *owner;
        auto tx = World::begin(store);
        auto domain = Binding::create(tx);
        auto ref = List::create(tx, domain, BranchWidth::children(2));
        const auto initial = World::publish(store, std::move(tx));
        check(List::view(initial, ref).length().is_zero());
        std::array<std::optional<typename S::published>, 8> snapshots;
        for (std::size_t epoch = 0; epoch < snapshots.size(); ++epoch) {
            auto writer = World::begin(store);
            auto captured = List::view(writer, ref);
            const auto previous = base::NumberAccess::raw(captured.length());
            for (std::uint64_t at = previous; at < previous + 31; ++at) {
                check(List::append(writer, ref, at) == ListIndex::at(at));
            }
            check(base::NumberAccess::raw(captured.length()) == previous);
            for (std::uint64_t at = 0; at < previous; ++at) {
                check(captured.at(ListIndex::at(at)) == at);
            }
            snapshots[epoch].emplace(World::publish(store, std::move(writer)));
            for (std::size_t prior = 0; prior <= epoch; ++prior) {
                auto view = List::view(*snapshots[prior], ref);
                const auto length = static_cast<std::uint64_t>((prior + 1) * 31);
                check(base::NumberAccess::raw(view.length()) == length);
                for (std::uint64_t at = 0; at < length; ++at) {
                    check(view.at(ListIndex::at(at)) == at);
                }
            }
        }
        auto final = List::view(*snapshots.back(), ref);
        const auto length = base::NumberAccess::raw(final.length());
        for (std::uint64_t cutoff = 0; cutoff <= length; ++cutoff) {
            check(final.partition_point([&](auto value) { return value < cutoff; }) ==
                  ListIndex::at(cutoff));
        }
        std::uint64_t visited = 0;
        final.for_each([&](ListIndex index, auto value) {
            check(index == ListIndex::at(visited) && value == visited);
            ++visited;
        });
        check(visited == length);
        auto abandoned = World::begin(store);
        List::append(abandoned, ref, length);
        World::abandon(store, std::move(abandoned));
        auto retry = World::begin(store);
        check(List::append(retry, ref, length) == ListIndex::at(length));
        static_cast<void>(World::publish(store, std::move(retry)));
    }
};

template <store::StoreWorld World, class Binding = RadixSlots<typename World::store>>
    requires store::CopyingStore<typename World::store>
struct HistoryAgainstModel {
    static void run() {
        using S = typename World::store;
        using History = GrowHistory<S, std::uint64_t, std::uint64_t, Binding>;
        auto owner = World::make_store();
        auto &store = *owner;
        auto tx = World::begin(store);
        auto domain = Binding::create(tx);
        auto ref = History::create(tx, domain, BranchWidth::children(4));
        std::vector<std::uint64_t> keys;
        for (std::uint64_t at = 0; at < 129; ++at) {
            keys.push_back(at * 3 + 1);
            History::append(tx, ref, keys.back(), at);
        }
        const auto snapshot = World::publish(store, std::move(tx));
        const auto history = History::view(snapshot, ref);
        for (std::uint64_t cutoff = 0; cutoff <= 390; ++cutoff) {
            const auto upper = std::upper_bound(keys.begin(), keys.end(), cutoff);
            const auto lower = std::lower_bound(keys.begin(), keys.end(), cutoff);
            const auto found = history.at_or_before(cutoff);
            const auto before = history.before(cutoff);
            check(found.has_value() == (upper != keys.begin()));
            check(before.has_value() == (lower != keys.begin()));
            if (found) {
                const auto index = static_cast<std::uint64_t>(upper - keys.begin() - 1);
                check(found->index() == ListIndex::at(index) && found->key() == keys[index] &&
                      found->value() == index);
            }
            if (before) {
                check(before->key() == *(lower - 1));
            }
        }
        auto writer = World::begin(store);
        bool rejected = false;
        try {
            History::append(writer, ref, keys.back(), std::uint64_t{0});
        } catch (const InvalidListUse &error) {
            rejected = error.fault() == ListFault::key_not_greater;
        }
        check(rejected);
        History::append(writer, ref, std::uint64_t{1000}, std::uint64_t{1000});
        World::abandon(store, std::move(writer));
        auto retry = World::begin(store);
        History::append(retry, ref, std::uint64_t{999}, std::uint64_t{999});
        const auto after = World::publish(store, std::move(retry));
        check(History::view(after, ref).latest()->key() == 999);
        check(history.latest()->key() == keys.back());
    }
};
} // namespace gyldan::grow_list::model_test
