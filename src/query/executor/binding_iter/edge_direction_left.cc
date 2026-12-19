#include "edge_direction_left.h"

void EdgeDirectionLeft::_begin(Binding& _parent_binding)
{
    parent_binding = &_parent_binding;
    child_iter->begin(_parent_binding);
}

bool EdgeDirectionLeft::_next()
{
    while (child_iter->next()) {
        if (value(from) != value(to)) {
            parent_binding->add(direction_var, ObjectId(ObjectId::DIRECTION_LEFT));
            return true;
        }
        if (loops == Loops::Forward) {
            parent_binding->add(direction_var, ObjectId(ObjectId::DIRECTION_RIGHT));
            return true;
        }
    }
    return false;
}

void EdgeDirectionLeft::_reset()
{
    child_iter->reset();
}

void EdgeDirectionLeft::assign_nulls()
{
    child_iter->assign_nulls();
}

void EdgeDirectionLeft::print(std::ostream& os, int indent, bool stats) const
{
    if (stats) {
        print_generic_stats(os, indent);
    }
    os << std::string(indent, ' ')
       << "EdgeDirectionLeft(loops: " << (loops == Loops::Forward ? "forward" : "skipped") << ")\n";
    child_iter->print(os, indent + 2, stats);
}
