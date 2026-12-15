#pragma once

#include <memory>
#include <vector>

#include <boost/unordered/unordered_flat_set.hpp>

#include "query/executor/binding_iter.h"

namespace GQL {

// The starts of a path search, each once for each row of the parent: the values that one variable
// takes in the rows of a scan, which is the part of the pattern from its first node to an element
// bound before the pattern. A node with two ways to that element is then searched once, and its
// pairs come back once.
//
// Where the first node has conditions of its own, a label or a property, the starts can also come
// from the scan of those conditions, from_own, as where nothing after the first node is bound: the
// search then finds which of them reach the bound element. For each row, two probes read the first
// steps of the two scans side by side, a row of each in turn: the edges of the bound element that
// from_bound starts with, and the nodes that from_own starts with. The starts of the row come from
// the scan whose first step ends first. A hub bound before the pattern is then not read whole for
// each row, nor a condition that many nodes meet beside a bound element with few edges, and the
// probes read at most about twice the shorter of the two first steps.
//
// The starts of a row are read whole, from the scan reset just before, ahead of the first search.
// The scan binds variables of the pattern that each search binds again. A scan that went on after
// a search, or that was positioned before the steps of the search began, could read them changed
// where a join of the scan opens a part of it later.
class DistinctStart : public BindingIter {
public:
    // from_bound: the part scanned from the bound element
    DistinctStart(std::unique_ptr<BindingIter> from_bound, VarId start);

    // from_own: the scan of the first node's own conditions; bound_probe and own_probe: the first
    // steps of from_bound and from_own alone
    DistinctStart(
        std::unique_ptr<BindingIter> from_bound,
        std::unique_ptr<BindingIter> from_own,
        std::unique_ptr<BindingIter> bound_probe,
        std::unique_ptr<BindingIter> own_probe,
        VarId start
    );

    void _begin(Binding& parent_binding) override;
    void _reset() override;
    bool _next() override;
    void assign_nulls() override;

    void print(std::ostream& os, int indent, bool stats) const override;

private:
    std::unique_ptr<BindingIter> from_bound;
    std::unique_ptr<BindingIter> from_own;
    std::unique_ptr<BindingIter> bound_probe;
    std::unique_ptr<BindingIter> own_probe;
    const VarId start;
    Binding* parent_binding = nullptr;

    bool loaded = false;
    std::vector<ObjectId> starts;
    size_t next_start = 0;
    boost::unordered_flat_set<uint64_t> seen;

    // the rows whose starts came from from_own, for print
    uint64_t rows_from_own = 0;

    void load();
};
} // namespace GQL
