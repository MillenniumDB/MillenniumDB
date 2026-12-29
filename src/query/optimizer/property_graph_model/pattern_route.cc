#include "pattern_route.h"

#include <algorithm>
#include <vector>

#include "query/parser/op/gql/graph_pattern/op_basic_graph_pattern.h"
#include "query/parser/op/gql/graph_pattern/op_edge.h"
#include "query/parser/op/gql/graph_pattern/op_graph_pattern.h"
#include "query/parser/op/gql/graph_pattern/op_linear_pattern.h"
#include "query/parser/op/gql/graph_pattern/op_node.h"
#include "query/parser/op/gql/graph_pattern/op_path_union.h"
#include "query/parser/op/gql/graph_pattern/op_repetition.h"
#include "query/parser/op/gql/graph_pattern/op_where.h"

namespace GQL {

namespace {
// Goes through the linear patterns of a path pattern in the order of the path
class Walk {
public:
    explicit Walk(const std::set<VarId>& vars_before_pattern) :
        vars_before_pattern(vars_before_pattern)
    { }

    bool has_quantifier = false;

    // no variable is in two linear patterns, where the later one would read it from the row and
    // not from the state. A variable bound before the pattern has one value in every state
    bool by_state = true;

    // a quantifier under a WHERE, which makes it part of a step (PatternShape)
    bool quantifier_under_where = false;

    // the variables of the linear patterns, but those bound before the pattern
    std::set<VarId> vars;
    // those of them inside a quantifier
    std::set<VarId> quantified_vars;

    const OpLinearPattern* first = nullptr;
    std::optional<VarId> first_var; // on the first element of the path

    std::optional<VarId> last_var; // on the last one

    void walk(const Op& op)
    {
        if (auto* sequence = dynamic_cast<const OpBasicGraphPattern*>(&op)) {
            for (auto& pattern : sequence->patterns) {
                walk(*pattern);
            }
        } else if (auto* nested = dynamic_cast<const OpGraphPattern*>(&op)) {
            walk(*nested->op);
        } else if (auto* where = dynamic_cast<const OpWhere*>(&op)) {
            wheres++;
            walk(*where->op);
            wheres--;
        } else if (auto* path_union = dynamic_cast<const OpPathUnion*>(&op)) {
            // a variable in two branches is not in two steps of a path
            const auto vars_before_union = vars;
            auto vars_after_union = vars;
            depth++;
            for (auto& branch : path_union->op_list) {
                vars = vars_before_union;
                walk(*branch);
                vars_after_union.insert(vars.begin(), vars.end());
            }
            depth--;
            vars = std::move(vars_after_union);
        } else if (auto* repetition = dynamic_cast<const OpRepetition*>(&op)) {
            has_quantifier = true;
            quantifier_under_where |= wheres > 0;
            depth++;
            quantifiers++;
            walk(*repetition->op);
            quantifiers--;
            depth--;
        } else if (auto* linear_pattern = dynamic_cast<const OpLinearPattern*>(&op)) {
            add(*linear_pattern);
        }
    }

private:
    const std::set<VarId>& vars_before_pattern;

    // how many quantifiers and unions the walk is inside of, how many quantifiers, and how many
    // WHEREs
    int depth = 0;
    int quantifiers = 0;
    int wheres = 0;

    bool seen_linear_pattern = false;

    void add(const OpLinearPattern& linear_pattern)
    {
        // the variables of its elements, as the planner lists them: an edge has two. A node that
        // MATCH COLLAPSE adds at an end of an edge pattern is not on the path
        std::vector<VarId> pattern_vars;
        std::set<VarId> off_path_vars;
        for (auto& element : linear_pattern.patterns) {
            if (auto* node = dynamic_cast<const OpNode*>(element.get())) {
                pattern_vars.push_back(node->id);
                if (!node->on_path) {
                    off_path_vars.insert(node->id);
                }
            } else if (auto* edge = dynamic_cast<const OpEdge*>(element.get())) {
                pattern_vars.push_back(edge->id);
                pattern_vars.push_back(edge->direction_var);
            }
        }

        // a variable twice in one linear pattern is a join inside its scan, which is one step
        for (auto var : std::set<VarId>(pattern_vars.begin(), pattern_vars.end())) {
            if (quantifiers > 0 && !vars_before_pattern.count(var)) {
                quantified_vars.insert(var);
            }
            if (!vars_before_pattern.count(var) && !vars.insert(var).second) {
                by_state = false;
            }
        }

        const auto size = pattern_vars.size();
        const bool edge_first = size >= 2 && off_path_vars.count(pattern_vars.front());
        const bool edge_last = size >= 3 && off_path_vars.count(pattern_vars.back());
        if (!seen_linear_pattern && depth == 0) {
            first = &linear_pattern;
            first_var = pattern_vars[edge_first ? 1 : 0];
        }
        seen_linear_pattern = true;

        // where the path goes on inside a quantifier or a union, no one element ends it
        last_var.reset();
        if (depth == 0) {
            last_var = pattern_vars[edge_last ? size - 3 : size - 1];
        }
    }
};
} // namespace

PatternRoute PatternRoute::of(
    const OpGraphPattern& pattern,
    const std::set<VarId>& vars_before_pattern,
    const Conditions& conditions
)
{
    Walk walk(vars_before_pattern);
    walk.walk(*pattern.op);

    PatternRoute route;
    route.first_linear_pattern = walk.first;
    route.last_var = walk.last_var;

    // With a restrictor, what can follow a path depends on what the path has used, not on its
    // state. Without a quantifier the iterators list every path, at no more cost.
    //
    // ALL SHORTEST keeps every path of a pair with the fewest edges, and SHORTEST k GROUP those with
    // the k fewest numbers of edges. The search finds them where
    // OpGraphPattern::searches_shortest_walks says it can, and no quantifier is under a WHERE. So it
    // does when every quantifier has an upper bound: the iterators would list every walk for
    // PathsPerPair to keep the shortest, as they do where the search cannot take the pattern (see
    // walks). They also do when every quantifier has an upper bound and an iteration of one may add
    // no edge: they return each walk once, where the search would find it once for each way to
    // place such iterations (OpGraphPattern::may_add_no_edge), as many as the bound allows
    const auto& mode = pattern.mode;
    const bool restricted = mode.restricted();
    const bool listed_once = pattern.bounded() && pattern.may_add_no_edge();
    const bool all_shortest = mode.selects_shortest_lengths() && pattern.searches_shortest_walks()
                           && !walk.quantifier_under_where && !listed_once;
    route.search = (mode.one_path_per_pair() || all_shortest) && !restricted && walk.has_quantifier
                && walk.by_state;

    // A condition over the pattern filters rows, and comes before the selector. After the search
    // a pair has the rows that the selector keeps, so it may only read the two ends, which hold
    // for every path of a pair or for none: of anything else, and of the path, it would see some
    // of many
    if (conditions.aggregate) {
        route.search = false;
    }
    for (auto var : conditions.vars) {
        const bool end = walk.first_var == var || walk.last_var == var;
        if ((walk.vars.count(var) && !end) || pattern.path_var_id == var) {
            route.search = false;
        }
    }

    // Off the search, a selector chooses from the paths that the iterators list: every walk, when
    // the pattern is bounded and so has finitely many
    const bool selects = !route.search && pattern.selects_per_pair() && pattern.bounded();
    route.walks = !restricted && (mode.selector == PathMode::ALL || selects);

    // Else, for SHORTEST k and ANY k over walks, from the first k that each quantifier keeps of an
    // element, where a condition over the pattern does not choose among them
    const bool reads_inside = conditions.aggregate
                           || std::any_of(conditions.vars.begin(), conditions.vars.end(), [&](VarId var) {
                                  return walk.quantified_vars.count(var) || pattern.path_var_id == var;
                              });
    route.by_element = mode.k_paths_per_pair() && !restricted && !pattern.bounded()
                    && pattern.iterations_alike() && !reads_inside;
    return route;
}
} // namespace GQL
