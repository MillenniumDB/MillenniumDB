#include "distinct_start.h"

#include <cassert>
#include <string>

namespace GQL {

DistinctStart::DistinctStart(std::unique_ptr<BindingIter> from_bound, VarId start) :
    DistinctStart(std::move(from_bound), nullptr, nullptr, nullptr, start)
{ }

DistinctStart::DistinctStart(
    std::unique_ptr<BindingIter> from_bound,
    std::unique_ptr<BindingIter> from_own,
    std::unique_ptr<BindingIter> bound_probe,
    std::unique_ptr<BindingIter> own_probe,
    VarId start
) :
    from_bound(std::move(from_bound)),
    from_own(std::move(from_own)),
    bound_probe(std::move(bound_probe)),
    own_probe(std::move(own_probe)),
    start(start)
{
    assert((this->from_own == nullptr) == (this->bound_probe == nullptr));
    assert((this->from_own == nullptr) == (this->own_probe == nullptr));
}

void DistinctStart::_begin(Binding& _parent_binding)
{
    parent_binding = &_parent_binding;
    from_bound->begin(_parent_binding);
    if (from_own) {
        from_own->begin(_parent_binding);
        bound_probe->begin(_parent_binding);
        own_probe->begin(_parent_binding);
    }
    loaded = false;
}

void DistinctStart::_reset()
{
    // the scan that load reads is reset there
    loaded = false;
}

void DistinctStart::load()
{
    starts.clear();
    seen.clear();
    next_start = 0;
    BindingIter* source = from_bound.get();
    if (from_own) {
        // a row of each first step in turn, until one of them ends: that one is the shorter
        bound_probe->reset();
        own_probe->reset();
        while (bound_probe->next()) {
            if (!own_probe->next()) {
                source = from_own.get();
                rows_from_own++;
                break;
            }
        }
    }
    // reset just before: what began after the scan, such as the steps of the search, may have
    // changed variables that a part of the scan opened later would read
    source->reset();
    while (source->next()) {
        const ObjectId value = (*parent_binding)[start];
        if (seen.insert(value.id).second) {
            starts.push_back(value);
        }
    }
    loaded = true;
}

bool DistinctStart::_next()
{
    if (!loaded) {
        load();
    }
    if (next_start >= starts.size()) {
        return false;
    }
    parent_binding->add(start, starts[next_start++]);
    return true;
}

void DistinctStart::assign_nulls()
{
    from_bound->assign_nulls();
    if (from_own) {
        from_own->assign_nulls();
        bound_probe->assign_nulls();
        own_probe->assign_nulls();
    }
}

void DistinctStart::print(std::ostream& os, int indent, bool stats) const
{
    if (stats) {
        print_generic_stats(os, indent);
    }
    os << std::string(indent, ' ') << "DistinctStart(?" << get_query_ctx().get_var_name(start);
    if (from_own) {
        os << ", from the bound element or the first node";
        if (stats) {
            os << ", rows from the first node: " << rows_from_own;
        }
    }
    os << ")\n";
    from_bound->print(os, indent + 2, stats);
    if (from_own) {
        from_own->print(os, indent + 2, stats);
    }
}
} // namespace GQL
