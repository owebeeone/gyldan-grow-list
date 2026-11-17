// Experimental layout/cost binding, not the production grow-list API.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>
#include <gyldan/radix_map/testing/inspect.h>
#include <gyldan/store/plain_store.h>

namespace experiment {
namespace gb = gyldan::base;
namespace gs = gyldan::store;
namespace rm = gyldan::radix_map;
using Word = gb::Fixed<gb::WireU64>;

class Id : public gb::TypedNumber<Id, std::uint64_t> {
  public:
    static constexpr Id at(std::uint64_t n) noexcept {
        return Id(n);
    }

  private:
    friend struct gb::NumberAccess;

    constexpr explicit Id(std::uint64_t n) noexcept : TypedNumber(n) {}

    static constexpr Id from_representation(std::uint64_t n) noexcept {
        return at(n);
    }
};
enum class Kind : std::uint64_t { value, branch, metadata };

struct Slot {
    Word kind;
    Word bits;
};

// Count persistent object bytes requested by the real Store. Host alignment,
// allocator bookkeeping, test-store directories and observation buffers are
// deliberately excluded. No production allocator change is needed.
struct Meter {
    static inline std::map<std::uint64_t, std::uint64_t> allocations;

    static std::byte *allocate(gb::ByteCount size, gb::Alignment alignment) {
        auto *result = gs::HostMemory::allocate(size, alignment);
        ++allocations[gb::NumberAccess::raw(size)];
        return result;
    }

    static void deallocate(std::byte *address, gb::ByteCount size,
                           gb::Alignment alignment) noexcept {
        gs::HostMemory::deallocate(address, size, alignment);
    }
};

using Store = gs::BasicStore<gs::Checking::unchecked, Meter>;
using Map = rm::RadixMap<Store, Id, Slot>;
using Inspect = rm::testing::Inspect<Map>;

void require(bool condition) {
    if (!condition) {
        throw std::runtime_error("immutable-slot experiment invariant failed");
    }
}

template <std::size_t Width> struct Branch {
    static constexpr auto store_type = gs::ObjectType::named("gbranch");
    Word level;
    Word children[Width];
};

template <std::size_t Width> class List {
    using Node = Branch<Width>;
    using Ref = typename Store::template fixed_ref<Node>;
    // Runtime-only fixture directory. A branch slot contains the stable token
    // used to retrieve its real fixed allocation here. This substitutes for a
    // mixed-slot production adapter, not for radix traversal or allocation.
    std::map<std::uint64_t, Ref> branches_;
    std::map<std::uint64_t, std::array<std::byte, sizeof(Node)>> original_;
    std::uint64_t next_ = 4;

    std::uint64_t reserve(std::uint64_t count) {
        const auto first = next_;
        next_ += count;
        return first;
    }

    static Slot slot(Kind kind, std::uint64_t bits) {
        return {static_cast<std::uint64_t>(kind), bits};
    }

    static void put(Store::transaction &tx, Map::Root &root, std::uint64_t id, Slot value) {
        root = Map::set(tx, root, Id::at(id), value);
    }

    static std::uint64_t read(const auto &view, const Map::Root &root, std::uint64_t id,
                              Kind kind) {
        const auto found = Map::find(view, root, Id::at(id));
        require(found.has_value() && found->kind.value() == static_cast<std::uint64_t>(kind));
        return found->bits.value();
    }

    void create_branch(Store::transaction &tx, Map::Root &root, std::uint64_t id,
                       std::uint64_t level, std::uint64_t previous = 0) {
        const auto first = reserve(Width);
        auto allocation = Ref::create(tx, [&](Node &node) {
            node.level = level;
            for (std::size_t at = 0; at < Width; ++at) {
                node.children[at] = first + at;
            }
            if (previous != 0) {
                node.children[0] = previous;
            }
        });
        branches_.emplace(id, allocation.ref);
        std::array<std::byte, sizeof(Node)> bytes{};
        std::memcpy(bytes.data(), allocation.ref.read(tx), sizeof(Node));
        original_.emplace(id, bytes);
        put(tx, root, id, slot(Kind::branch, id));
    }

  public:
    void append(Store::transaction &tx, Map::Root &root, std::uint64_t ordinal) {
        auto root_id = ordinal == 0 ? reserve(1) : read(tx, root, 2, Kind::metadata);
        auto level = ordinal == 0 ? 1 : read(tx, root, 3, Kind::metadata);
        std::uint64_t capacity = Width;
        for (std::uint64_t step = 1; step < level; ++step) {
            capacity *= Width;
        }
        if (ordinal == 0) {
            create_branch(tx, root, root_id, level);
        }
        if (ordinal == capacity) {
            const auto old = root_id;
            root_id = reserve(1);
            create_branch(tx, root, root_id, ++level, old);
            capacity *= Width;
        }
        auto node_id = root_id;
        auto remaining = ordinal;
        auto span = capacity;
        for (auto depth = level; depth != 0; --depth) {
            require(read(tx, root, node_id, Kind::branch) == node_id);
            const auto *node = branches_.at(node_id).read(tx);
            require(node->level.value() == depth);
            span /= Width;
            const auto child = node->children[static_cast<std::size_t>(remaining / span)].value();
            remaining %= span;
            if (depth == 1) {
                require(!Map::find(tx, root, Id::at(child)).has_value());
                put(tx, root, child, slot(Kind::value, ordinal));
            } else {
                if (!Map::find(tx, root, Id::at(child)).has_value()) {
                    create_branch(tx, root, child, depth - 1);
                }
                node_id = child;
            }
        }
        put(tx, root, 1, slot(Kind::metadata, ordinal + 1));
        put(tx, root, 2, slot(Kind::metadata, root_id));
        put(tx, root, 3, slot(Kind::metadata, level));
    }

    std::uint64_t get(const auto &view, const Map::Root &root, std::uint64_t ordinal) const {
        require(ordinal < read(view, root, 1, Kind::metadata));
        auto id = read(view, root, 2, Kind::metadata);
        const auto level = read(view, root, 3, Kind::metadata);
        std::uint64_t span = Width;
        for (std::uint64_t step = 1; step < level; ++step) {
            span *= Width;
        }
        for (auto depth = level; depth != 0; --depth) {
            require(read(view, root, id, Kind::branch) == id);
            const auto *node = branches_.at(id).read(view);
            require(node->level.value() == depth);
            span /= Width;
            id = node->children[static_cast<std::size_t>(ordinal / span)].value();
            ordinal %= span;
        }
        return read(view, root, id, Kind::value);
    }

    void check_branches(const auto &view, const Map::Root &root) const {
        for (const auto &[id, ref] : branches_) {
            const auto *node = ref.read(view);
            // A branch's ordered reserved IDs are immutable; only the first
            // child of a newly grown root can point to an earlier allocation.
            require(read(view, root, id, Kind::branch) == id);
            require(std::memcmp(original_.at(id).data(), node, sizeof(Node)) == 0);
            for (std::size_t at = 2; at < Width; ++at) {
                require(node->children[at].value() == node->children[1].value() + at - 1);
            }
        }
    }
};

std::uint64_t baseline(std::uint64_t count, std::uint64_t batch) {
    Meter::allocations.clear();
    Store store;
    auto root = Map::empty();
    for (std::uint64_t begin = 0; begin < count; begin += batch) {
        auto tx = store.begin();
        for (auto at = begin; at < std::min(count, begin + batch); ++at) {
            for (std::uint64_t id = 1; id <= 3; ++id) {
                const Slot value{static_cast<std::uint64_t>(Kind::metadata), at + 1};
                root = Map::set(tx, root, Id::at(id), value);
            }
        }
        static_cast<void>(store.publish(std::move(tx)));
    }
    std::uint64_t bytes = 0;
    for (const auto &[size, number] : Meter::allocations) {
        bytes += size * number;
    }
    return bytes;
}

template <std::size_t Width>
void run(std::uint64_t count, std::uint64_t batch, std::uint64_t common) {
    Meter::allocations.clear();
    Store store;
    List<Width> list;
    auto root = Map::empty();

    struct Snapshot {
        Store::published view;
        Map::Root root;
        std::uint64_t length;
    };

    std::vector<Snapshot> snapshots;
    for (std::uint64_t begin = 0; begin < count; begin += batch) {
        auto tx = store.begin();
        const auto end = std::min(count, begin + batch);
        for (auto at = begin; at < end; ++at) {
            list.append(tx, root, at);
        }
        auto view = store.publish(std::move(tx));
        if (begin == 0 || end == count || end == count / 2) {
            snapshots.push_back({view, root, end});
        }
    }
    const auto allocations = Meter::allocations;
    const auto view = store.latest();
    for (std::uint64_t at = 0; at < count; ++at) {
        require(list.get(view, root, at) == at);
    }
    for (const auto &snapshot : snapshots) {
        require(list.get(snapshot.view, snapshot.root, snapshot.length - 1) == snapshot.length - 1);
        require(Map::find(snapshot.view, snapshot.root, Id::at(1))->bits.value() ==
                snapshot.length);
    }
    list.check_branches(view, root);
    auto saved_list = list;
    auto tx = store.begin();
    auto abandoned = root;
    list.append(tx, abandoned, count);
    store.abandon(std::move(tx));
    list = std::move(saved_list);
    require(list.get(view, root, count - 1) == count - 1);
    auto retry = store.begin();
    auto retried = root;
    list.append(retry, retried, count);
    const auto after_retry = store.publish(std::move(retry));
    require(list.get(after_retry, retried, count) == count);
    require(Map::find(view, root, Id::at(1))->bits.value() == count);
    const auto branch_size = sizeof(typename Inspect::Branch);
    const auto leaf_size = sizeof(typename Inspect::Leaf);
    std::uint64_t bytes = 0;
    for (const auto &[size, number] : allocations) {
        bytes += size * number;
    }
    const auto number = [&](std::size_t size) {
        const auto found = allocations.find(size);
        return found == allocations.end() ? std::uint64_t{0} : found->second;
    };
    std::cout << Width << ',' << count << ',' << batch << ',' << branch_size << ',' << leaf_size
              << ',' << number(branch_size) << ',' << number(leaf_size) << ','
              << sizeof(Branch<Width>) << ',' << number(sizeof(Branch<Width>)) << ',' << bytes
              << ',' << common << ',' << bytes - common << '\n';
}
} // namespace experiment

int main(int argc, char **argv) {
    try {
        const bool small = argc == 2 && std::string_view(argv[1]) == "--small";
        const std::uint64_t count = small ? 256 : 65536;
        std::cout << std::unitbuf;
        std::cout
            << "grow_width,appends,batch,radix_branch_bytes,radix_leaf_bytes,radix_branches_allocated,"
               "radix_leaves_allocated,grow_branch_bytes,grow_branches_allocated,total_object_bytes,"
               "metadata_baseline_bytes,incremental_object_bytes\n";
        for (const auto batch : std::array<std::uint64_t, 2>{1, 64}) {
            const auto common = experiment::baseline(count, batch);
            experiment::run<2>(count, batch, common);
            experiment::run<16>(count, batch, common);
            experiment::run<64>(count, batch, common);
            experiment::run<256>(count, batch, common);
        }
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
