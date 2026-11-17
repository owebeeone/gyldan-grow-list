#include <gyldan/grow_list/grow_history.h>
#include <gyldan/store/plain_store.h>
bool other_translation_unit();

int main() {
    using S = gyldan::store::PlainStore;
    using History = gyldan::grow_list::GrowHistory<S, std::uint64_t, std::uint64_t>;
    S store;
    auto tx = store.begin();
    auto domain = History::Domain::create(tx);
    auto history = History::create(tx, domain);
    History::append(tx, history, std::uint64_t{5}, std::uint64_t{42});
    const auto view = store.publish(std::move(tx));
    const auto found = History::view(view, history).at_or_before(std::uint64_t{6});
    return found && found->value() == 42 && other_translation_unit() ? 0 : 1;
}
