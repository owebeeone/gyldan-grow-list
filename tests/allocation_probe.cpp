#include "allocation_probe.h"
#include <cstdlib>
#include <cstdio>
#include <exception>
#include <new>

namespace {
thread_local bool observing = false;
thread_local std::uint64_t attempts = 0;
thread_local std::uint64_t fail_at = 0;
} // namespace

void *operator new(std::size_t size) {
    if (observing) {
        ++attempts;
        if (attempts == fail_at) {
            throw std::bad_alloc();
        }
    }
    if (void *result = std::malloc(size == 0 ? 1 : size)) {
        return result;
    }
    throw std::bad_alloc();
}

void *operator new[](std::size_t size) {
    return ::operator new(size);
}

void *operator new(std::size_t size, const std::nothrow_t &) noexcept {
    try {
        return ::operator new(size);
    } catch (...) {
        return nullptr;
    }
}

void *operator new[](std::size_t size, const std::nothrow_t &tag) noexcept {
    return ::operator new(size, tag);
}

void operator delete(void *p) noexcept {
    std::free(p);
}

void operator delete[](void *p) noexcept {
    std::free(p);
}

void operator delete(void *p, std::size_t) noexcept {
    std::free(p);
}

void operator delete[](void *p, std::size_t) noexcept {
    std::free(p);
}

void operator delete(void *p, const std::nothrow_t &) noexcept {
    std::free(p);
}

void operator delete[](void *p, const std::nothrow_t &) noexcept {
    std::free(p);
}

void begin_allocation_probe(std::optional<gyldan::store::CreationOrdinal> failure) noexcept {
    attempts = 0;
    fail_at = failure ? gyldan::base::NumberAccess::raw(*failure) : 0;
    observing = true;
}

gyldan::store::OperationCount end_allocation_probe() noexcept {
    observing = false;
    return gyldan::store::OperationCount::of(attempts);
}

void install_probe_termination_diagnostics() noexcept {
    std::set_terminate([] {
        std::fprintf(stderr, "unexpected termination at allocation %llu (injected failure %llu)\n",
                     static_cast<unsigned long long>(attempts),
                     static_cast<unsigned long long>(fail_at));
        std::_Exit(EXIT_FAILURE);
    });
}
