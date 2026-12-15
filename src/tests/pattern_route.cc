#include <iostream>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "query/optimizer/property_graph_model/pattern_route.h"
#include "query/parser/expr/gql/expr_var.h"
#include "query/parser/op/gql/graph_pattern/op_basic_graph_pattern.h"
#include "query/parser/op/gql/graph_pattern/op_edge.h"
#include "query/parser/op/gql/graph_pattern/op_graph_pattern.h"
#include "query/parser/op/gql/graph_pattern/op_linear_pattern.h"
#include "query/parser/op/gql/graph_pattern/op_node.h"
#include "query/parser/op/gql/graph_pattern/op_path_union.h"
#include "query/parser/op/gql/graph_pattern/op_repetition.h"
#include "query/parser/op/gql/graph_pattern/op_where.h"
#include "query/query_context.h"

// Which path patterns PatternSearch answers, and where each starts and ends. Each pattern is built
// as the rewriter leaves the query in its comment

using namespace GQL;

typedef bool TestFunction();

VarId var(const std::string& name)
{
    return get_query_ctx().get_or_create_var(name);
}

template<typename... Parts>
std::vector<std::unique_ptr<Op>> list(Parts&&... parts)
{
    std::vector<std::unique_ptr<Op>> res;
    (res.push_back(std::forward<Parts>(parts)), ...);
    return res;
}

// (a), or (a)-[e]->(b)-[f]->(c) and so on: nodes and edges in turn
std::unique_ptr<Op> linear(const std::vector<std::string>& names)
{
    std::vector<std::unique_ptr<Op>> elements;
    for (size_t i = 0; i < names.size(); i++) {
        if (i % 2 == 0) {
            elements.push_back(std::make_unique<OpNode>(var(names[i])));
        } else {
            elements.push_back(std::make_unique<OpEdge>(
                var(names[i - 1]),
                var(names[i + 1]),
                var(names[i]),
                var("." + names[i]),
                OpEdge::Directed
            ));
        }
    }
    return std::make_unique<OpLinearPattern>(std::move(elements));
}

// MATCH COLLAPSE: an edge pattern, with a node at each end, of which on_path are on the path
std::unique_ptr<Op> edge_pattern(
    const std::string& from,
    bool from_on_path,
    const std::string& edge,
    const std::string& to,
    bool to_on_path
)
{
    return std::make_unique<OpLinearPattern>(list(
        std::make_unique<OpNode>(var(from), from_on_path),
        std::make_unique<OpEdge>(var(from), var(to), var(edge), var("." + edge), OpEdge::Directed),
        std::make_unique<OpNode>(var(to), to_on_path)
    ));
}

template<typename... Parts>
std::unique_ptr<Op> sequence(Parts&&... parts)
{
    return std::make_unique<OpBasicGraphPattern>(list(std::forward<Parts>(parts)...));
}

// a part in parentheses
std::unique_ptr<Op> group(std::unique_ptr<Op> op)
{
    return std::make_unique<OpGraphPattern>(std::move(op), PathMode());
}

// (-[e]->)+, as the rewriter leaves it: ((x)-[e]->(y))+
std::unique_ptr<Op> plus(const std::string& x, const std::string& e, const std::string& y)
{
    return std::make_unique<OpRepetition>(group(sequence(linear({ x, e, y }))), 1, std::nullopt);
}

template<typename... Branches>
std::unique_ptr<Op> either(Branches&&... branches)
{
    return std::make_unique<OpPathUnion>(list(std::forward<Branches>(branches)...));
}

// a WHERE with one condition
std::unique_ptr<Op> where(std::unique_ptr<Op> op, const std::string& condition)
{
    std::vector<std::unique_ptr<Expr>> exprs;
    exprs.push_back(std::make_unique<ExprVar>(var(condition)));
    return std::make_unique<OpWhere>(std::move(op), std::move(exprs));
}

PathMode mode(PathMode::Selector selector, PathMode::Restrictor restrictor = PathMode::DEFAULT)
{
    PathMode res;
    res.selector = selector;
    res.restrictor = restrictor;
    return res;
}

const PathMode ANY_MODE = mode(PathMode::ANY);

std::set<VarId> vars(const std::vector<std::string>& names)
{
    std::set<VarId> res;
    for (auto& name : names) {
        res.insert(var(name));
    }
    return res;
}

// A path pattern p, as the planner asks for its route
struct Query {
    std::unique_ptr<Op> path;
    PathMode mode = ANY_MODE;
    // the variables that the conditions over the pattern read
    std::vector<std::string> read = {};
    // the variables bound before the pattern
    std::vector<std::string> bound = {};
    // one of the conditions aggregates
    bool aggregate = false;
};

void print(std::ostream& os, const OpLinearPattern* linear_pattern)
{
    if (linear_pattern == nullptr) {
        os << "none";
        return;
    }
    os << "the linear pattern";
    for (auto& element : linear_pattern->patterns) {
        os << " " << *element->get_all_vars().begin();
    }
}

bool differs(const std::string& test, Query query, const std::string& expected)
{
    OpGraphPattern pattern(std::move(query.path), query.mode, var("p"));
    const auto route = PatternRoute::of(pattern, vars(query.bound), { query.aggregate, vars(query.read) });
    std::stringstream received;
    received << (route.search ? "searched" : "listed") << "; first: ";
    print(received, route.first_linear_pattern);
    received << "; last variable: ";
    if (route.last_var) {
        received << *route.last_var;
    } else {
        received << "none";
    }
    if (received.str() != expected) {
        std::cerr << test << ": received\n  " << received.str() << "\nexpected\n  " << expected << "\n";
        return true;
    }
    return false;
}

// (a) (-[e]->)+ (b)
std::unique_ptr<Op> plain()
{
    return sequence(linear({ "a" }), plus("x", "e", "y"), linear({ "b" }));
}

// (a)-[e]->(m) (-[f]->)+ (b)
std::unique_ptr<Op> with_inner_node()
{
    return sequence(linear({ "a", "e", "m" }), plus("x", "f", "y"), linear({ "b" }));
}

// The path under ANY, with conditions over it that read these variables
Query reading(std::unique_ptr<Op> path, std::vector<std::string> read, std::vector<std::string> bound = {})
{
    return { std::move(path), ANY_MODE, std::move(read), std::move(bound) };
}

const std::string PLAIN = "; first: the linear pattern ?a; last variable: ?b";
const std::string INNER = "; first: the linear pattern ?a ?e ?m; last variable: ?b";

// MATCH ANY (a)-[e]->(b) is not searched: the iterators list every path of a pattern without a
// quantifier. MATCH ANY (a) ((-[e]->)+ | -[f]->) (b) is: its quantifier is in a union
bool quantifier()
{
    bool error = differs(
        "no quantifier",
        { sequence(linear({ "a", "e", "b" })) },
        "listed; first: the linear pattern ?a ?e ?b; last variable: ?b"
    );
    auto in_a_union = group(either(sequence(plus("x", "e", "y")), sequence(linear({ "u", "f", "w" }))));
    error |= differs(
        "a quantifier in a union",
        { sequence(linear({ "a" }), std::move(in_a_union), linear({ "b" })) },
        "searched" + PLAIN
    );
    return error;
}

// MATCH ANY SHORTEST (a) (-[e]->)+ (b): ANY SHORTEST and SHORTEST 1 are searched as ANY is, also as
// WALK. No other selector is, nor any of them under TRAIL, ACYCLIC or SIMPLE
bool selectors()
{
    auto any_2 = mode(PathMode::ANY);
    any_2.path_count = 2;
    bool error = differs("ANY SHORTEST", { plain(), mode(PathMode::ANY_SHORTEST) }, "searched" + PLAIN);
    error |= differs("SHORTEST 1", { plain(), mode(PathMode::SHORTEST_PATH_COUNT) }, "searched" + PLAIN);
    error |= differs("ANY WALK", { plain(), mode(PathMode::ANY, PathMode::WALK) }, "searched" + PLAIN);
    error |= differs("ALL SHORTEST", { plain(), mode(PathMode::ALL_SHORTEST) }, "listed" + PLAIN);
    error |= differs("ANY 2", { plain(), any_2 }, "listed" + PLAIN);
    error |= differs("ANY TRAIL", { plain(), mode(PathMode::ANY, PathMode::TRAIL) }, "listed" + PLAIN);
    error |= differs("ANY ACYCLIC", { plain(), mode(PathMode::ANY, PathMode::ACYCLIC) }, "listed" + PLAIN);
    error |= differs("ANY SIMPLE", { plain(), mode(PathMode::ANY, PathMode::SIMPLE) }, "listed" + PLAIN);
    return error;
}

// MATCH ANY (a)-[e]->(m) (-[f]->)+ (m)-[g]->(b): m is in two linear patterns, and the second would
// read it from the row. Not so when m is bound before the pattern, when it is twice in one linear
// pattern, or in two branches of a union; but a variable of one branch may not come again after it
bool variable_twice()
{
    const std::string ENDS = "; first: the linear pattern ?a ?e ?m; last variable: ?b";
    auto apart = [] {
        return sequence(linear({ "a", "e", "m" }), plus("x", "f", "y"), linear({ "m", "g", "b" }));
    };
    bool error = differs("in two linear patterns", { apart() }, "listed" + ENDS);
    error |= differs("bound before the pattern", { apart(), ANY_MODE, {}, { "m" } }, "searched" + ENDS);
    // MATCH ANY (a)-[e]->(m)-[g]->(a) (-[f]->)+ (b)
    error |= differs(
        "twice in one linear pattern",
        { sequence(linear({ "a", "e", "m", "g", "a" }), plus("x", "f", "y"), linear({ "b" })) },
        "searched; first: the linear pattern ?a ?e ?m ?g ?a; last variable: ?b"
    );
    // MATCH ANY ((a)-[e]->(m) | (a)-[g]->(m)) (-[f]->)+ (b)
    auto to_m = group(either(sequence(linear({ "a", "e", "m" })), sequence(linear({ "a", "g", "m" }))));
    error |= differs(
        "in two branches",
        { sequence(std::move(to_m), plus("x", "f", "y"), linear({ "b" })) },
        "searched; first: none; last variable: ?b"
    );
    // MATCH ANY ((a)-[e]->(m) | (a)-[g]->(n)) (-[f]->)+ (n)
    auto to_m_or_n = group(either(sequence(linear({ "a", "e", "m" })), sequence(linear({ "a", "g", "n" }))));
    error |= differs(
        "in a branch and after the union",
        { sequence(std::move(to_m_or_n), plus("x", "f", "y"), linear({ "n" })) },
        "listed; first: none; last variable: ?n"
    );
    return error;
}

// MATCH ANY (a)-[e]->(m) (-[f]->)+ (b WHERE ...): after the search there is one row for each pair,
// so a condition over the pattern may read a and b, and what is bound before the pattern, but not
// m, nor the path, and it may not aggregate
bool conditions()
{
    bool error = differs("the two ends", reading(with_inner_node(), { "a", "b" }), "searched" + INNER);
    error |= differs("an inner node", reading(with_inner_node(), { "b", "m" }), "listed" + INNER);
    error |= differs("the path", reading(with_inner_node(), { "p" }), "listed" + INNER);
    error |= differs("an aggregate", { with_inner_node(), ANY_MODE, {}, {}, true }, "listed" + INNER);
    error |= differs(
        "a variable of an earlier MATCH",
        reading(with_inner_node(), { "b", "c" }, { "c" }),
        "searched" + INNER
    );
    return error;
}

// Where the path starts or ends inside a quantifier or a union, no linear pattern is its first or
// its last. Parentheses and a WHERE inside the pattern change nothing
bool ends()
{
    // MATCH ANY (a) (-[e]->)+ (b WHERE b.v > a.v) (-[f]->)+ : b does not end the path
    auto goes_on = sequence(linear({ "a" }), plus("x", "e", "y"), linear({ "b" }), plus("u", "f", "w"));
    bool error = differs(
        "a quantifier last",
        reading(std::move(goes_on), { "a", "b" }),
        "listed; first: the linear pattern ?a; last variable: none"
    );
    // MATCH ANY (a) (-[e]->)+ (-[f]->(b) | -[g]->(b))
    auto to_b = group(either(sequence(linear({ "u", "f", "b" })), sequence(linear({ "w", "g", "b" }))));
    error |= differs(
        "a union last",
        { sequence(linear({ "a" }), plus("x", "e", "y"), std::move(to_b)) },
        "searched; first: the linear pattern ?a; last variable: none"
    );
    // MATCH ANY (-[e]->)+ (b), with no node put before the quantifier
    error |= differs(
        "a quantifier first",
        { sequence(plus("x", "e", "y"), linear({ "b" })) },
        "searched; first: none; last variable: ?b"
    );
    // MATCH ANY ((a)-[e]->(m) WHERE e.w > 1) (-[f]->)+ ((b))
    auto first = where(group(sequence(linear({ "a", "e", "m" }))), "c");
    error |= differs(
        "parentheses and a WHERE",
        { sequence(std::move(first), plus("x", "f", "y"), group(sequence(linear({ "b" })))) },
        "searched" + INNER
    );
    return error;
}

// MATCH COLLAPSE ANY -[s]->(m) (-[e]->)+ (n)-[t]-> : the path starts and ends with an edge, and a
// condition over the pattern may read those two edges, not the nodes beside them
bool edges_at_the_ends()
{
    auto path = [] {
        return sequence(
            edge_pattern("u", false, "s", "m", true),
            plus("x", "e", "y"),
            edge_pattern("n", true, "t", "w", false)
        );
    };
    const std::string ENDS = "; first: the linear pattern ?u ?s ?m; last variable: ?t";
    bool error = differs("the two edges", reading(path(), { "s", "t" }), "searched" + ENDS);
    error |= differs("the node after the first edge", reading(path(), { "m" }), "listed" + ENDS);
    error |= differs("the node before the last edge", reading(path(), { "n" }), "listed" + ENDS);
    return error;
}

int main()
{
    QueryContext ctx;
    QueryContext::set_query_ctx(&ctx);

    std::vector<TestFunction*> tests;

    tests.push_back(&quantifier);
    tests.push_back(&selectors);
    tests.push_back(&variable_twice);
    tests.push_back(&conditions);
    tests.push_back(&ends);
    tests.push_back(&edges_at_the_ends);

    auto error = false;

    for (auto& test_func : tests) {
        if (test_func()) {
            error = true;
        }
    }

    return error;
}
