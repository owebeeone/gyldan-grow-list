#pragma once
#include <bit>
#include <cstdint>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <gyldan/base/number.h>

namespace gyldan::grow_list {
enum class ListFault {
    index_past_length,
    empty_length,
    impossible_shape,
    key_not_greater,
    exhausted,
    reentrant_append
};

class InvalidListUse : public std::logic_error {
    ListFault reason_;

  public:
    explicit InvalidListUse(ListFault reason)
        : std::logic_error("grow-list operation refused"), reason_(reason) {}

    ListFault fault() const noexcept {
        return reason_;
    }
};

class ListIndex : public base::TypedNumber<ListIndex, std::uint64_t> {
  public:
    static constexpr ListIndex at(std::uint64_t n) noexcept {
        return ListIndex(n);
    }

    static constexpr ListIndex first() noexcept {
        return at(0);
    }

    constexpr ListIndex next() const {
        if (raw() == std::numeric_limits<std::uint64_t>::max()) {
            throw InvalidListUse(ListFault::exhausted);
        }
        return at(raw() + 1);
    }

  private:
    friend struct base::NumberAccess;

    constexpr explicit ListIndex(std::uint64_t n) noexcept : TypedNumber(n) {}

    static constexpr ListIndex from_representation(std::uint64_t n) noexcept {
        return at(n);
    }
};

class ListLength : public base::TypedNumber<ListLength, std::uint64_t> {
  public:
    static constexpr ListLength entries(std::uint64_t n) noexcept {
        return ListLength(n);
    }

    static constexpr ListLength zero() noexcept {
        return entries(0);
    }

    constexpr bool is_zero() const noexcept {
        return raw() == 0;
    }

    constexpr bool holds(ListIndex i) const noexcept {
        return base::NumberAccess::raw(i) < raw();
    }

    constexpr ListIndex next_index() const noexcept {
        return ListIndex::at(raw());
    }

    constexpr ListIndex last() const {
        if (is_zero()) {
            throw InvalidListUse(ListFault::empty_length);
        }
        return ListIndex::at(raw() - 1);
    }

    class Iterator {
        ListIndex index_;

      public:
        using value_type = ListIndex;
        using difference_type = std::ptrdiff_t;
        using iterator_category = std::forward_iterator_tag;

        constexpr explicit Iterator(ListIndex i = ListIndex::first()) : index_(i) {}

        constexpr ListIndex operator*() const noexcept {
            return index_;
        }

        constexpr Iterator &operator++() {
            index_ = index_.next();
            return *this;
        }

        constexpr Iterator operator++(int) {
            auto old = *this;
            ++*this;
            return old;
        }

        friend constexpr bool operator==(const Iterator &, const Iterator &) = default;
    };

    constexpr Iterator begin() const noexcept {
        return Iterator(ListIndex::first());
    }

    constexpr Iterator end() const noexcept {
        return Iterator(next_index());
    }

  private:
    friend struct base::NumberAccess;

    constexpr explicit ListLength(std::uint64_t n) noexcept : TypedNumber(n) {}

    static constexpr ListLength from_representation(std::uint64_t n) noexcept {
        return entries(n);
    }
};

class BranchWidth : public base::TypedNumber<BranchWidth, std::uint64_t> {
  public:
    static constexpr BranchWidth children(std::uint64_t n) {
        if (n < 2 || n > 256 || !std::has_single_bit(n)) {
            throw InvalidListUse(ListFault::impossible_shape);
        }
        return BranchWidth(n);
    }

    static constexpr BranchWidth standard() noexcept {
        return BranchWidth(16);
    }

  private:
    friend struct base::NumberAccess;

    constexpr explicit BranchWidth(std::uint64_t n) noexcept : TypedNumber(n) {}

    static constexpr BranchWidth from_representation(std::uint64_t n) {
        return children(n);
    }
};

class SlotId : public base::TypedNumber<SlotId, std::uint64_t> {
  public:
    static constexpr SlotId at(std::uint64_t n) noexcept {
        return SlotId(n);
    }

    static constexpr SlotId none() noexcept {
        return at(0);
    }

  private:
    friend struct base::NumberAccess;

    constexpr explicit SlotId(std::uint64_t n) noexcept : TypedNumber(n) {}

    static constexpr SlotId from_representation(std::uint64_t n) noexcept {
        return at(n);
    }
};
} // namespace gyldan::grow_list
