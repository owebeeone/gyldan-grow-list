#pragma once
#include <optional>
#include <gyldan/store/types.h>
void begin_allocation_probe(
    std::optional<gyldan::store::CreationOrdinal> failure = std::nullopt) noexcept;
gyldan::store::OperationCount end_allocation_probe() noexcept;
void install_probe_termination_diagnostics() noexcept;
