#pragma once

#include <memory>
#include <set>

#include "growing_path.h"
#include "path_binding.h"
#include "query/executor/binding.h"
#include "query/id.h"

class PathBindingIter {
public:
    virtual ~PathBindingIter() = default;

    virtual void begin(Binding&) = 0;
    virtual void reset() = 0;
    virtual void assign_nulls() = 0;

    // Assigns an empty list to each variable contained in the iterator
    virtual void assign_empty() = 0;

    // Resets the iterator to the paths that can be concatenated to a path ending at left_boundary
    virtual void set_left_boundary(const PathElement& left_boundary) = 0;

    // Assigns the rightmost variable and resets the iterator
    virtual void set_right_boundary(ObjectId left_boundary) = 0;

    virtual std::unique_ptr<PathBinding> next() = 0;
    virtual void print(std::ostream& os, int indent, bool stats) = 0;

    // The other way to list the paths, in place of next: on one path, which the iterators of the
    // pattern extend in turn, each from where the one on its left ends. start_onto comes after begin,
    // reset or set_left_boundary, with the path as the iterators on the left leave it
    virtual void start_onto(GrowingPath& path)
    {
        start_of_part = path.mark();
    }

    // Cuts off what this iterator's last path added and adds the next one that keeps the path mode.
    // Without one it returns false, and the path is as start_onto found it
    virtual bool next_onto(GrowingPath& path)
    {
        path.cut(start_of_part);
        while (auto part = next()) {
            if (path.extend(std::move(*part))) {
                return true;
            }
        }
        return false;
    }

    // Whether what the iterator lists depends on its left boundary alone, and on no variable that is
    // bound before it. It adds its own variables to vars
    virtual bool depends_on_boundary_alone(std::set<VarId>&) const
    {
        return false;
    }

private:
    GrowingPath::Mark start_of_part;
};
