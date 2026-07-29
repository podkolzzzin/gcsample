#pragma once

#include "collector.h"

namespace go_cshared_adapter
{

// Benchmark-only adapter for a real Go runtime built as a C shared library.
// C++ sees opaque runtime/cgo.Handle values; the object graph remains in Go.
class GoCSharedCollector : public comparison::Collector
{
public:
    GoCSharedCollector();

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
    comparison::ObjectIdentity Identity(
        comparison::RootToken root) const override;
    comparison::ObjectIdentity Identity(
        comparison::WeakToken weak) const override;
    bool Collect(
        comparison::MutatorToken mutator,
        comparison::CollectionKind kind) override;
    bool CollectionInProgress() const override;
    comparison::Metrics GetMetrics() const override;
    bool ValidateHeap(std::string* error) const override;
};

} // namespace go_cshared_adapter
