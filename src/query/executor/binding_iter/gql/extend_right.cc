#include "extend_right.h"

#include "linear_pattern_path.h"

namespace GQL {

ExtendRight::ExtendRight(std::unique_ptr<PathBindingIter>&& left, std::unique_ptr<PathBindingIter>&& right) :
    left(std::move(left)),
    right(std::move(right))
{
    if (const auto* pattern = dynamic_cast<const LinearPatternPath*>(this->right.get())) {
        std::set<VarId> vars;
        keeps_right = pattern->depends_on_boundary_alone(vars);
        if (keeps_right && pattern->is_any_node()) {
            any_node.emplace_back().push_right(PathElement::node({}), pattern->get_vars().front());
        }
    }
}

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
        if (left_on_path && next_right_onto(path)) {
            return true;
        }
        left_on_path = left->next_onto(path);
        if (!left_on_path) {
            return false;
        }
        const auto& end = path.get().end_element();
        if (!any_node.empty()) {
            any_node.front().elements.front().element = PathElement::node(end.end_node());
            right_paths = &any_node;
        } else if (keeps_right) {
            right_paths = kept_right.from(end, *right);
        } else {
            right->set_left_boundary(end);
        }
        if (right_paths != nullptr) {
            next_right = 0;
            left_path = path.mark();
        } else {
            right->start_onto(path);
        }
    }
}

bool ExtendRight::next_right_onto(GrowingPath& path)
{
    if (right_paths == nullptr) {
        return right->next_onto(path);
    }
    path.cut(left_path);
    while (next_right < right_paths->size()) {
        const auto& part = (*right_paths)[next_right++];
        if (path.extend(part)) {
            // what comes after it in the pattern may read its variables, which its scan leaves in the row
            for (auto& [element, vars] : part.elements) {
                for (auto var : vars) {
                    parent_binding->add(var, element.id);
                }
            }
            return true;
        }
    }
    return false;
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
    os << "ExtendRight(" << (keeps_right ? "keeps right" : "") << ")\n";
    left->print(os, indent + 2, stats);
    right->print(os, indent + 2, stats);
}

} // namespace GQL
