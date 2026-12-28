#include "extend_right.h"

namespace GQL {

ExtendRight::ExtendRight(std::unique_ptr<PathBindingIter>&& left, std::unique_ptr<PathBindingIter>&& right) :
    left(std::move(left)),
    right(std::move(right))
{ }

void ExtendRight::begin(Binding& binding)
{
    parent_binding = &binding;
    left->begin(binding);
    right->begin(binding);
    started = false;
}

void ExtendRight::reset()
{
    left->reset();
    started = false;
}

void ExtendRight::set_left_boundary(const PathElement& boundary)
{
    left->set_left_boundary(boundary);
    started = false;
}

void ExtendRight::set_right_boundary(ObjectId boundary)
{
    right->set_right_boundary(boundary);
}

void ExtendRight::next_left()
{
    left_list = left->next();
    left_has_value = left_list != nullptr;

    if (left_has_value) {
        right->set_left_boundary(left_list->end_element());
    }
}

std::unique_ptr<PathBinding> ExtendRight::next()
{
    if (!started) {
        started = true;
        next_left();
    }
    while (left_has_value) {
        right_list = right->next();
        if (right_list != nullptr) {
            return left_list->joined(*right_list);
        } else {
            next_left();
        }
    }
    return nullptr;
}

void ExtendRight::start_onto(GrowingPath& path)
{
    left->start_onto(path);
    left_on_path = false;
}

bool ExtendRight::next_onto(GrowingPath& path)
{
    while (true) {
        if (left_on_path && right->next_onto(path)) {
            return true;
        }
        left_on_path = left->next_onto(path);
        if (!left_on_path) {
            return false;
        }
        right->set_left_boundary(path.get().end_element());
        right->start_onto(path);
    }
}

void ExtendRight::assign_nulls()
{
    left->assign_nulls();
    right->assign_nulls();
}

void ExtendRight::assign_empty()
{
    left->assign_empty();
    right->assign_empty();
}

void ExtendRight::print(std::ostream& os, int indent, bool stats)
{
    os << std::string(indent, ' ');
    os << "ExtendRight()\n";
    left->print(os, indent + 2, stats);
    right->print(os, indent + 2, stats);
}

} // namespace GQL
