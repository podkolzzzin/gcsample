#pragma once

#include "collector.h"

#include <memory>

namespace go_port
{

// Staged Go 1.22.2 GC port with precise span/bitmap allocation, concurrent
// marking, per-mutator caches and hybrid-barrier buffers, worker-local mark
// queues with stealing, assists, feedback pacing, sweeping, and scavenging.
// See docs/go-gc-port.md for the remaining runtime-fidelity boundaries.
class GoCollector : public comparison::Collector
{
public:
    GoCollector();
    ~GoCollector();

    const char* Name() const override;
    comparison::Capabilities GetCapabilities() const override;
    comparison::TypeToken DefineType(const comparison::TypeSpec& spec) override;
    comparison::MutatorToken AttachMutator() override;
    void DetachMutator(comparison::MutatorToken mutator) override;
    void Poll(comparison::MutatorToken mutator) override;
    comparison::RootToken Allocate(
        comparison::MutatorToken mutator,
        comparison::TypeToken type) override;
    comparison::RootToken Load(
        comparison::MutatorToken mutator,
        comparison::RootToken owner,
        size_t pointerField) override;
    bool Store(
        comparison::MutatorToken mutator,
        comparison::RootToken owner,
        size_t pointerField,
        comparison::RootToken value) override;
    void ReleaseRoot(
        comparison::MutatorToken mutator,
        comparison::RootToken root) override;
    comparison::WeakToken MakeWeak(comparison::RootToken root) override;
    bool WeakAlive(comparison::WeakToken weak) const override;
    void ReleaseWeak(comparison::WeakToken weak) override;
    size_t DrainFinalizers(
        std::vector<comparison::ObjectIdentity>* finalized) override;
    comparison::ObjectIdentity Identity(comparison::RootToken root) const override;
    comparison::ObjectIdentity Identity(comparison::WeakToken weak) const override;
    bool Collect(
        comparison::MutatorToken mutator,
        comparison::CollectionKind kind) override;
    bool CollectionInProgress() const override;
    comparison::Metrics GetMetrics() const override;
    bool ValidateHeap(std::string* error) const override;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace go_port
