#include "node_property_plan.h"

#include <algorithm>

#include "graph_models/gql/gql_model.h"
#include "query/executor/binding_iter/index_scan.h"
#include "query/optimizer/property_graph_model/plan/leapfrog_columns.h"

using namespace GQL;

NodePropertyPlan::NodePropertyPlan(Id object, Id key, Id value) :
    object(object),
    key(key),
    value(value),
    object_assigned(object.is_OID()),
    key_assigned(key.is_OID()),
    value_assigned(value.is_OID())
{ }

double NodePropertyPlan::estimate_cost() const
{
    return estimate_output_size();
}

double NodePropertyPlan::estimate_output_size() const
{
    if (object_assigned) {
        // the scan is a check
        return 1;
    }
    // the key and the value are constants
    if (!value_count) {
        // the catalog counts the nodes of each key by the key's whole id
        const auto& counts = gql_model.catalog.node_key2total_count;
        const auto found_key = counts.find(key.get_OID().id);
        const double key_count = found_key == counts.end() ? 0 : found_key->second;
        // exact up to a few leaves of the index, read once while the plan is made; above that, a
        // tenth of the key's count, as System R takes an equality without statistics
        constexpr uint64_t LIMIT = 1024;
        bool interruption_requested = false;
        const Record<3> min = { key.get_OID().id, value.get_OID().id, 0 };
        const Record<3> max = { key.get_OID().id, value.get_OID().id, UINT64_MAX };
        auto range = gql_model.key_value_node->get_range(&interruption_requested, min, max);
        uint64_t found = 0;
        while (found <= LIMIT && range.next() != nullptr) {
            found++;
        }
        value_count = found <= LIMIT ? found : std::max<double>(LIMIT + 1, key_count / 10);
    }
    return *value_count;
}

std::set<VarId> NodePropertyPlan::get_vars() const
{
    std::set<VarId> result;
    if (object.is_var() && !object_assigned) {
        result.insert(object.get_var());
    }
    if (key.is_var() && !key_assigned) {
        result.insert(key.get_var());
    }
    if (value.is_var() && !value_assigned) {
        result.insert(value.get_var());
    }
    return result;
}

void NodePropertyPlan::set_input_vars(const std::set<VarId>& input_vars)
{
    set_input_var(input_vars, object, &object_assigned);
    set_input_var(input_vars, key, &key_assigned);
    set_input_var(input_vars, value, &value_assigned);
}

std::unique_ptr<BindingIter> NodePropertyPlan::get_binding_iter() const
{
    std::array<std::unique_ptr<ScanRange>, 3> ranges;

    if (object_assigned) {
        ranges[0] = ScanRange::get(object, object_assigned);
        ranges[1] = ScanRange::get(key, key_assigned);
        ranges[2] = ScanRange::get(value, value_assigned);
        return std::make_unique<IndexScan<3>>(*gql_model.node_key_value, std::move(ranges));
    } else {
        ranges[0] = ScanRange::get(key, key_assigned);
        ranges[1] = ScanRange::get(value, value_assigned);
        ranges[2] = ScanRange::get(object, object_assigned);
        return std::make_unique<IndexScan<3>>(*gql_model.key_value_node, std::move(ranges));
    }
}

bool NodePropertyPlan::get_leapfrog_iter(
    std::vector<std::unique_ptr<LeapfrogIter>>& leapfrog_iters,
    std::vector<VarId>& var_order,
    uint_fast32_t& enumeration_level
) const
{
    // the key and the value are constants
    const auto& index = *gql_model.key_value_node;
    const auto o = leapfrog_place(object, object_assigned, var_order, enumeration_level);
    return add_leapfrog_iter(leapfrog_iters, index, { key, value, object }, { -1, -1, o });
}

void NodePropertyPlan::print(std::ostream& os, int indent) const
{
    os << std::string(indent, ' ');
    os << "NodeProperty(";
    os << "object: " << object;
    os << ", key: " << key;
    os << ", value: " << value;
    os << ")";
}
