#include "union_path.h"

namespace GQL {

UnionPath::UnionPath(std::vector<std::unique_ptr<PathBindingIter>>&& iters) :
    iters(std::move(iters))
{ }

void UnionPath::begin(Binding& binding)
{
    parent_binding = &binding;
    // the first branch is the current one again: its scan may bind variables as it begins
    current_iter = 0;
    iters[0]->begin(binding);
    begun.assign(iters.size(), false);
    begun[0] = true;
}

void UnionPath::reset()
{
    if (current_iter < iters.size()) {
        iters[current_iter]->assign_nulls();
    }

    current_iter = 0;
    iters[0]->reset();
}

void UnionPath::set_left_boundary(const PathElement& boundary)
{
    parent_boundary = boundary;

    if (current_iter < iters.size()) {
        iters[current_iter]->assign_nulls();
    }
    current_iter = 0;
    iters[0]->set_left_boundary(boundary);
}

void UnionPath::set_right_boundary(ObjectId boundary)
{
    parent_boundary = PathElement::node(boundary);

    if (current_iter < iters.size()) {
        iters[current_iter]->assign_nulls();
    }
    current_iter = 0;
    iters[0]->set_right_boundary(boundary);
}

std::unique_ptr<PathBinding> UnionPath::next()
{
    while (current_iter < iters.size()) {
        auto list = iters[current_iter]->next();
        if (list != nullptr) {
            return list;
        }
        next_branch();
    }
    return nullptr;
}

void UnionPath::next_branch()
{
    iters[current_iter]->assign_nulls();
    current_iter++;
    if (current_iter < iters.size()) {
        // a branch is begun once; then its boundary or a reset starts it again
        if (!begun[current_iter]) {
            iters[current_iter]->begin(*parent_binding);
            begun[current_iter] = true;
        } else if (!parent_boundary) {
            iters[current_iter]->reset();
        }
        if (parent_boundary) {
            iters[current_iter]->set_left_boundary(*parent_boundary);
        }
    }
}

void UnionPath::start_onto(GrowingPath& path)
{
    iters[current_iter]->start_onto(path);
}

bool UnionPath::next_onto(GrowingPath& path)
{
    while (current_iter < iters.size()) {
        if (iters[current_iter]->next_onto(path)) {
            return true;
        }
        next_branch();
        if (current_iter < iters.size()) {
            iters[current_iter]->start_onto(path);
        }
    }
    return false;
}

void UnionPath::assign_nulls()
{
    if (current_iter < iters.size()) {
        iters[current_iter]->assign_nulls();
    }
}

void UnionPath::assign_empty()
{
    if (current_iter < iters.size()) {
        iters[current_iter]->assign_empty();
    }
}

void UnionPath::print(std::ostream& os, int indent, bool stats)
{
    os << std::string(indent, ' ');
    os << "UnionPath()\n";
    for (auto& iter : iters) {
        iter->print(os, indent + 2, stats);
    }
}
} // namespace GQL
