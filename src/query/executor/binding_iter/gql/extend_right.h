#pragma once

#include <ostream>
#include <string>

#include "kept_paths.h"
#include "path_binding_iter.h"

namespace GQL {

class ExtendRight : public PathBindingIter {
public:
    ExtendRight(std::unique_ptr<PathBindingIter>&& left, std::unique_ptr<PathBindingIter>&& right);

    void begin(Binding& binding) override;
    void reset() override;
    void set_left_boundary(const PathElement& boundary) override;
    void set_right_boundary(ObjectId boundary) override;
    std::unique_ptr<PathBinding> next() override;
    void assign_nulls() override;
    void assign_empty() override;

    void start_onto(GrowingPath& path) override;
    bool next_onto(GrowingPath& path) override;

    void print(std::ostream& os, int indent = 0, bool stats = false) override;

private:
    std::unique_ptr<PathBindingIter> left;
    std::unique_ptr<PathBindingIter> right;

    std::unique_ptr<PathBinding> left_list = nullptr;
    std::unique_ptr<PathBinding> right_list = nullptr;

    // whether next has asked for the first path of the left side: next_onto asks for it otherwise
    bool started = false;
    bool left_has_value = false;

    // next_onto: whether the path holds a path of the left side
    bool left_on_path = false;

    // next_onto: a right side that is a linear pattern alone need not be run for each path of the
    // left side. What it lists from an element is kept, if it depends on the element alone, as that
    // of a last node with a label does; and one node that may be any is a path of that node. With a
    // filter over it, it is run: a filter also writes the properties that it reads into the row
    bool keeps_right = false;
    KeptPaths kept_right;
    KeptPaths::Paths any_node;
    // what the right side lists for the path of the left side, the next of it, and that path; null:
    // the right side is run
    const KeptPaths::Paths* right_paths = nullptr;
    size_t next_right = 0;
    GrowingPath::Mark left_path;

    bool next_right_onto(GrowingPath& path);

    // The next path of the left side, for next, with the right side set to go on from it
    void next_left();

    Binding* parent_binding;
};
} // namespace GQL
