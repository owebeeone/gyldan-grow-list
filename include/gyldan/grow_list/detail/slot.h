#pragma once
#include <array>
#include <cstring>
#include <memory>
#include <gyldan/store/reference.h>

namespace gyldan::grow_list::detail {
using Word = base::Fixed<base::WireU64>;
using InlineBytes = std::array<std::byte, 8>;
enum class SlotKind : std::uint64_t { empty, inline_value, allocation };

template <class S> struct Slot {
    SlotKind kind = SlotKind::empty;
    const std::byte *data = nullptr;
    typename S::template fixed_ref<std::byte> target{};
    Slot() = default;

    // This is a runtime semantic value with borrowed storage, never plain data.
    Slot(const Slot &other) : kind(other.kind), data(other.data), target(other.target) {}

    Slot(Slot &&) = default;
    Slot &operator=(const Slot &) = default;

    static Slot null() {
        return {};
    }

    static Slot inline_value(const InlineBytes &bytes) {
        Slot s;
        s.kind = SlotKind::inline_value;
        s.data = bytes.data();
        return s;
    }

    static Slot allocation(typename S::template fixed_ref<std::byte> ref) {
        Slot s;
        s.kind = SlotKind::allocation;
        s.target = std::move(ref);
        return s;
    }
};

template <class S> struct StoredSlot {
    friend struct store::LayoutAccess;
    using Ref = typename S::template stored_fixed_ref<std::byte>;
    Word kind{};

    union Payload {
        InlineBytes bytes;
        Ref target;

        Payload() : bytes{} {}
    } payload;

    StoredSlot() = default;
    StoredSlot(const StoredSlot &) = delete;
    StoredSlot &operator=(const StoredSlot &) = delete;

  private:
    void clone_word(const StoredSlot &source) noexcept {
        if (source.kind.value() == static_cast<std::uint64_t>(SlotKind::allocation)) {
            std::construct_at(&payload.target);
            store::LayoutAccess::clone_field(payload.target, source.payload.target);
        } else {
            std::construct_at(&payload.bytes);
            std::memcpy(payload.bytes.data(), source.payload.bytes.data(), payload.bytes.size());
        }
        kind = source.kind;
    }
};
} // namespace gyldan::grow_list::detail

namespace gyldan::base {
template <class S> struct holds_no_address<grow_list::detail::Slot<S>> : std::false_type {};
} // namespace gyldan::base

namespace gyldan::store {
template <class S> struct ValueBinding<grow_list::detail::Slot<S>, S> {
    using held = grow_list::detail::StoredSlot<S>;
    using read = grow_list::detail::Slot<S>;

    template <class View> static read read_value(const View &view, const held &stored) {
        using Kind = grow_list::detail::SlotKind;
        switch (static_cast<Kind>(stored.kind.value())) {
        case Kind::empty:
            return read::null();
        case Kind::inline_value:
            return read::inline_value(stored.payload.bytes);
        case Kind::allocation:
            return read::allocation(stored.payload.target.load(view));
        }
        throw base::Damaged(base::Damage::unknown_kind);
    }
};

template <class S> class PreparedWrite<S, grow_list::detail::StoredSlot<S>> {
    using Field = grow_list::detail::StoredSlot<S>;
    using Value = grow_list::detail::Slot<S>;
    typename S::lease_context context_;
    Field *field_;
    // Capture the provider encoding while the destination transaction is live.
    Field encoded_{};

  public:
    PreparedWrite(typename S::lease_context context, Field *field, const Value &value)
        : context_(std::move(context)), field_(field) {
        context_.validate();
        if (value.kind == grow_list::detail::SlotKind::allocation) {
            auto &target = *std::construct_at(&encoded_.payload.target);
            if constexpr (requires { target.capture_assignment(context_, value.target); }) {
                target.capture_assignment(context_, value.target);
            } else {
                context_.validate_assignment(value.target);
                target.install(value.target);
            }
        } else if (value.kind == grow_list::detail::SlotKind::inline_value) {
            if (value.data == nullptr) {
                throw base::Damaged(base::Damage::inconsistent);
            }
            auto &bytes = encoded_.payload.bytes;
            std::memcpy(bytes.data(), value.data, bytes.size());
        } else if (value.kind != grow_list::detail::SlotKind::empty) {
            throw base::Damaged(base::Damage::unknown_kind);
        }
        encoded_.kind = static_cast<std::uint64_t>(value.kind);
    }

    PreparedWrite(const PreparedWrite &) = delete;
    PreparedWrite &operator=(const PreparedWrite &) = delete;

    PreparedWrite(PreparedWrite &&other) noexcept
        : context_(std::move(other.context_)), field_(std::exchange(other.field_, nullptr)) {
        LayoutAccess::clone_field(encoded_, other.encoded_);
    }

    void install() && noexcept {
        if (field_ == nullptr) {
            std::terminate();
        }
        // clone_field also begins the lifetime of inline entries in the holder.
        LayoutAccess::clone_field(*field_, encoded_);
        context_.assigned(field_);
        field_ = nullptr;
    }
};

template <class S> class FieldSlot<S, grow_list::detail::StoredSlot<S>> {
    typename S::lease_context context_;
    grow_list::detail::StoredSlot<S> *field_;

  public:
    FieldSlot(typename S::lease_context context, grow_list::detail::StoredSlot<S> *field)
        : context_(std::move(context)), field_(field) {}

    auto prepare(const grow_list::detail::Slot<S> &value) const {
        return PreparedWrite<S, grow_list::detail::StoredSlot<S>>(context_, field_, value);
    }

    void store(const grow_list::detail::Slot<S> &value) const {
        std::move(prepare(value)).install();
    }
};
} // namespace gyldan::store
