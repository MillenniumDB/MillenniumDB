#pragma once

#include "query/executor/binding_iter.h"
#include "query/id.h"

// Marks the edges of its child as walked against their direction. A directed loop leads from its node
// to the same node either way, so it is walked one way only, forward, and is one path element whatever
// the pattern that matches it. Where the plan also reads the edges walked forward, as -[e]- and <-[e]->
// do, a loop is listed there and skipped here; elsewhere it is marked here as walked forward
class EdgeDirectionLeft : public BindingIter {
public:
    enum class Loops {
        Forward, // a loop is marked DIRECTION_RIGHT
        Skip, // a loop is skipped: the plan lists it with the edges walked forward
    };

    // `from` and `to` are the ends of the edge, which the child binds or reads
    EdgeDirectionLeft(std::unique_ptr<BindingIter>&& iter, VarId edge_var, Id from, Id to, Loops loops) :
        child_iter(std::move(iter)),
        direction_var(edge_var),
        from(from),
        to(to),
        loops(loops)
    { }

    void print(std::ostream& os, int indent, bool stats) const override;
    void _begin(Binding& parent_binding) override;
    bool _next() override;
    void _reset() override;
    void assign_nulls() override;

    std::unique_ptr<BindingIter> child_iter;
    VarId direction_var;

private:
    Binding* parent_binding;
    Id from;
    Id to;
    Loops loops;

    ObjectId value(Id id) const
    {
        return id.is_var() ? (*parent_binding)[id.get_var()] : id.get_OID();
    }
};
