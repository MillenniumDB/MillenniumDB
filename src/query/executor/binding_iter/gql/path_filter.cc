#include "path_filter.h"

#include <algorithm>

#include "graph_models/gql/conversions.h"
#include "graph_models/gql/gql_model.h"
#include "query/executor/binding_iter/binding_expr/binding_expr_printer.h"
#include "query/executor/binding_iter/binding_expr/gql/binding_expr_and.h"

using namespace GQL;

PathFilter::PathFilter(
    std::unique_ptr<PathBindingIter> child_iter,
    std::vector<std::unique_ptr<BindingExpr>>&& filters,
    std::set<VarId>&& read_vars,
    const std::vector<ExprProperty>& properties,
    const std::vector<VarId>& endpoint_edges
) :
    child_iter(std::move(child_iter)),
    read_vars(std::move(read_vars)),
    filters(std::move(filters))
{
    for (auto& edge : endpoint_edges) {
        auto& ends = get_query_ctx().edge_endpoints.at(edge);
        std::array<std::unique_ptr<ScanRange>, 3> ranges { ScanRange::get(edge, true),
                                                           ScanRange::get(ends.source, false),
                                                           ScanRange::get(ends.destination, false) };
        // an undirected edge is not in this index: its ends stay null
        endpoint_scans.emplace_back(*gql_model.edge_from_to, std::move(ranges));
        ends_read.push_back({ edge, ends.source, ends.destination, {} });
        ends_read.back().slots.resize(1 << SLOT_BITS);
    }
    for (auto& e : properties) {
        std::array<std::unique_ptr<ScanRange>, 3> ranges { ScanRange::get(e.object, true),
                                                           ScanRange::get(e.key),
                                                           ScanRange::get(e.value, false) };
        if (e.type == VarType::Node) {
            prop_scans.emplace_back(*gql_model.node_key_value, std::move(ranges));
        } else {
            prop_scans.emplace_back(*gql_model.edge_key_value, std::move(ranges));
        }
        properties_read.push_back({ e.object, e.value, {} });
        properties_read.back().slots.resize(1 << SLOT_BITS);
    }
}

void PathFilter::begin(Binding& binding)
{
    parent_binding = &binding;
    child_iter->begin(binding);
    for (auto& scan : endpoint_scans) {
        scan.begin(binding);
    }
    for (auto& scan : prop_scans) {
        scan.begin(binding);
    }
}

void PathFilter::reset()
{
    child_iter->reset();
}

void PathFilter::set_left_boundary(const PathElement& boundary)
{
    child_iter->set_left_boundary(boundary);
}

void PathFilter::set_right_boundary(ObjectId boundary)
{
    child_iter->set_right_boundary(boundary);
}

std::unique_ptr<PathBinding> PathFilter::next()
{
    while (auto path = child_iter->next()) {
        results_checked++;
        for (size_t i = 0; i < endpoint_scans.size(); i++) {
            auto& [edge, source, destination, slots] = ends_read[i];
            auto element = (*parent_binding)[edge];
            auto& read = slots[slot(element)];
            if (read[0] != element) {
                endpoint_scans[i].assign_nulls();
                endpoint_scans[i].reset();
                endpoint_scans[i].next();
                read = { element, (*parent_binding)[source], (*parent_binding)[destination] };
            }
            parent_binding->add(source, read[1]);
            parent_binding->add(destination, read[2]);
        }
        for (size_t i = 0; i < prop_scans.size(); i++) {
            auto& [object, value, slots] = properties_read[i];
            auto element = (*parent_binding)[object];
            auto& read = slots[slot(element)];
            if (read[0] != element) {
                prop_scans[i].assign_nulls();
                prop_scans[i].reset();
                prop_scans[i].next();
                read = { element, (*parent_binding)[value] };
            }
            parent_binding->add(value, read[1]);
        }

        bool pass_filters = true;
        for (auto& filter : filters) {
            if (!is_true(*filter)) {
                pass_filters = false;
                break;
            }
        }
        if (pass_filters) {
            results_passed++;
            return path;
        }
    }
    return nullptr;
}

bool PathFilter::is_true(BindingExpr& filter) const
{
    if (skipped != nullptr) {
        if (&filter == skipped) {
            return true;
        }
        // a conjunction is true if each of its conjuncts is
        if (auto* conjunction = dynamic_cast<BindingExprAnd*>(&filter)) {
            for (auto& conjunct : conjunction->and_list) {
                if (!is_true(*conjunct)) {
                    return false;
                }
            }
            return true;
        }
    }
    return Conversions::to_boolean(filter.eval(*parent_binding)).is_true();
}

VarId PathFilter::owner_of(VarId var) const
{
    for (auto& read : properties_read) {
        if (read.value == var) {
            return read.object;
        }
    }
    for (auto& read : ends_read) {
        if (read.source == var || read.destination == var) {
            return read.edge;
        }
    }
    return var;
}

void PathFilter::assign_nulls()
{
    // The ends and properties it read stay: an element bound before the pattern may have had them
    // read already, and what follows the pattern reads them from the row
    child_iter->assign_nulls();
}

void PathFilter::assign_empty()
{
    child_iter->assign_empty();
}

bool PathFilter::depends_on_boundary_alone(std::set<VarId>& vars) const
{
    return child_iter->depends_on_boundary_alone(vars)
        && std::includes(vars.begin(), vars.end(), read_vars.begin(), read_vars.end());
}

void PathFilter::print(std::ostream& os, int indent, bool stats)
{
    if (stats) {
        os << std::string(indent, ' ') << "[checked: " << results_checked << " passed: " << results_passed
           << "]\n";
    }
    os << std::string(indent, ' ') << "PathFilter(\n";
    {
        BindingExprPrinter printer(os, indent, stats);
        for (auto& filter : filters) {
            os << std::string(indent + 2, ' ');
            printer.print(*filter);
            os << "\n";
        }
    }
    os << std::string(indent, ' ') << ")\n";
    child_iter->print(os, indent + 2, stats);
}
