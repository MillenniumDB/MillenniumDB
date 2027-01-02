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
// WALK, and ALL SHORTEST is over walks (see all_shortest). No other selector is, nor any of them
// under TRAIL, ACYCLIC or SIMPLE
bool selectors()
{
    auto any_2 = mode(PathMode::ANY);
    any_2.path_count = 2;
    auto groups_2 = mode(PathMode::SHORTEST_GROUP_COUNT);
    groups_2.path_count = 2;
    auto trail_groups_2 = mode(PathMode::SHORTEST_GROUP_COUNT, PathMode::TRAIL);
    trail_groups_2.path_count = 2;
    bool error = differs("ANY SHORTEST", { plain(), mode(PathMode::ANY_SHORTEST) }, "searched" + PLAIN);
    error |= differs("SHORTEST 1", { plain(), mode(PathMode::SHORTEST_PATH_COUNT) }, "searched" + PLAIN);
    error |= differs("ANY WALK", { plain(), mode(PathMode::ANY, PathMode::WALK) }, "searched" + PLAIN);
    error |= differs("ALL SHORTEST", { plain(), mode(PathMode::ALL_SHORTEST) }, "searched" + PLAIN);
    error |= differs(
        "ALL SHORTEST TRAIL",
        { plain(), mode(PathMode::ALL_SHORTEST, PathMode::TRAIL) },
        "listed" + PLAIN
    );
    error |= differs("SHORTEST 2 GROUP", { plain(), groups_2 }, "searched" + PLAIN);
    error |= differs("SHORTEST 2 TRAIL GROUP", { plain(), trail_groups_2 }, "listed" + PLAIN);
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

// MATCH COLLAPSE: -[e]->, or -[e]->()-[f]-> and so on, with the node at each end on the path or not
std::unique_ptr<Op>
    collapsed(const std::vector<std::string>& edges, bool from_on_path = false, bool to_on_path = false)
{
    const auto node = [&](size_t i) {
        return var(i < edges.size() ? ".before " + edges[i] : ".after " + edges.back());
    };
    std::vector<std::unique_ptr<Op>> elements;
    for (size_t i = 0; i < edges.size(); i++) {
        elements.push_back(std::make_unique<OpNode>(node(i), i > 0 || from_on_path));
        elements.push_back(std::make_unique<OpEdge>(
            node(i),
            node(i + 1),
            var(edges[i]),
            var("." + edges[i]),
            OpEdge::Directed
        ));
    }
    elements.push_back(std::make_unique<OpNode>(node(edges.size()), to_on_path));
    return std::make_unique<OpLinearPattern>(std::move(elements));
}

PathMode
    paths(PathMode::Selector selector, uint64_t count, PathMode::Restrictor restrictor = PathMode::DEFAULT)
{
    auto res = mode(selector, restrictor);
    res.path_count = count;
    return res;
}

const PathMode SHORTEST_2 = paths(PathMode::SHORTEST_PATH_COUNT, 2);

bool by_element_differs(const std::string& test, Query query, bool expected)
{
    OpGraphPattern pattern(std::move(query.path), query.mode, var("p"));
    const auto route = PatternRoute::of(pattern, vars(query.bound), { query.aggregate, vars(query.read) });
    if (route.by_element != expected) {
        std::cerr << test << ": the selector " << (expected ? "does not choose" : "chooses")
                  << " from the first k walks of each element\n";
        return true;
    }
    return false;
}

// MATCH SHORTEST 2 (a) (-[e]->)+ (b): SHORTEST k and ANY k over walks with an unbounded quantifier
// choose from the first k walks that each quantifier keeps of an element. No other selector does,
// nor do they under a restrictor or over a bounded pattern, nor where a condition over the pattern
// reads inside a quantifier or the path, or aggregates: it would choose among those walks
bool by_element()
{
    bool error = by_element_differs("SHORTEST 2", { plain(), SHORTEST_2 }, true);
    error |= by_element_differs("ANY 2", { plain(), paths(PathMode::ANY, 2) }, true);
    error |= by_element_differs("SHORTEST 1", { plain(), paths(PathMode::SHORTEST_PATH_COUNT, 1) }, false);
    error |= by_element_differs("ALL SHORTEST", { plain(), mode(PathMode::ALL_SHORTEST) }, false);
    error |= by_element_differs(
        "SHORTEST 2 GROUP",
        { plain(), paths(PathMode::SHORTEST_GROUP_COUNT, 2) },
        false
    );
    error |= by_element_differs(
        "SHORTEST 2 TRAIL",
        { plain(), paths(PathMode::SHORTEST_PATH_COUNT, 2, PathMode::TRAIL) },
        false
    );
    // MATCH SHORTEST 2 (a) (-[e]->){1,3} (b)
    auto up_to_3 = std::make_unique<OpRepetition>(group(sequence(linear({ "x", "e", "y" }))), 1, 3);
    error |= by_element_differs(
        "a bounded pattern",
        { sequence(linear({ "a" }), std::move(up_to_3), linear({ "b" })), SHORTEST_2 },
        false
    );
    // MATCH SHORTEST 2 (a)-[e]->(m) (-[f]->)+ (b), under a condition that reads these
    error |= by_element_differs(
        "an inner node",
        {
            with_inner_node(),
            SHORTEST_2,
            { "a", "m" }
    },
        true
    );
    error |= by_element_differs("inside the quantifier", { with_inner_node(), SHORTEST_2, { "f" } }, false);
    error |= by_element_differs("the path", { with_inner_node(), SHORTEST_2, { "p" } }, false);
    error |= by_element_differs("an aggregate", { with_inner_node(), SHORTEST_2, {}, {}, true }, false);
    return error;
}

// MATCH SHORTEST 2 (a) (-[e]-> | -[f]->()-[g]->)+ (b): not where an iteration of a quantifier may
// add more edges than another, as the first walks to reach an element are then not the shortest.
// Under MATCH COLLAPSE an iteration that begins and ends at an edge shares its first edge with the
// iteration before, and adds one edge fewer than it has
bool iterations_alike()
{
    auto over = [](std::unique_ptr<Op> body) {
        auto quantifier = std::make_unique<OpRepetition>(group(std::move(body)), 1, std::nullopt);
        return Query { sequence(linear({ "a" }), std::move(quantifier), linear({ "b" })), SHORTEST_2 };
    };
    auto twice = [](std::unique_ptr<Op> body) {
        return sequence(std::make_unique<OpRepetition>(group(std::move(body)), 2, 2));
    };
    auto one = [] {
        return sequence(linear({ "x", "e", "y" }));
    };
    auto two = [](const std::string& e, const std::string& f) {
        return sequence(linear({ "x", e, "z", f, "y" }));
    };

    bool error = by_element_differs("one edge or two", over(either(one(), two("f", "g"))), false);
    error |= by_element_differs("two edges either way", over(either(two("e", "f"), two("g", "h"))), true);
    // ((-[e]->)+ -[f]->)+ and ((-[e]->){2})+
    error |= by_element_differs(
        "a quantifier inside",
        over(sequence(plus("x", "e", "z"), linear({ "z", "f", "y" }))),
        false
    );
    error |= by_element_differs("an exact quantifier inside", over(twice(one())), true);

    // MATCH COLLAPSE SHORTEST 2 (a) ( -[e]->()-[f]-> )+ (b), and the body in its other forms
    error |= by_element_differs("from an edge to an edge", over(sequence(collapsed({ "e", "f" }))), true);
    error |= by_element_differs("one edge, shared", over(sequence(collapsed({ "e" }))), false);
    error |= by_element_differs("one edge to a node", over(sequence(collapsed({ "e" }, false, true))), true);
    error |= by_element_differs(
        "from an edge or from a node",
        over(either(sequence(collapsed({ "e", "f" })), sequence(collapsed({ "g", "h" }, true, false)))),
        false
    );
    error |= by_element_differs(
        "to an edge or to a node",
        over(either(sequence(collapsed({ "e", "f" })), sequence(collapsed({ "g", "h" }, false, true)))),
        false
    );
    // ( -[e]->()-[f]-> ( -[g]-> ) | -[h]->()-[i]-> )+ : f and g are one edge, so two either way
    error |= by_element_differs(
        "two parts that meet at an edge",
        over(either(
            sequence(collapsed({ "e", "f" }), group(sequence(collapsed({ "g" })))),
            sequence(collapsed({ "h", "i" }))
        )),
        true
    );
    // ( ( -[e]->()-[f]-> ){2} | -[g]->()-[h]->()-[i]-> )+ : three edges either way; not with a fourth
    error |= by_element_differs(
        "two edges twice or three",
        over(either(twice(collapsed({ "e", "f" })), sequence(collapsed({ "g", "h", "i" })))),
        true
    );
    error |= by_element_differs(
        "two edges twice or four",
        over(either(twice(collapsed({ "e", "f" })), sequence(collapsed({ "g", "h", "i", "j" })))),
        false
    );
    return error;
}

// MATCH ALL SHORTEST (a) (-[e]->)+ (b) is searched where a search finds every shortest walk of each
// pair (OpGraphPattern::searches_shortest_walks): it runs each quantifier itself, with its body as
// one step that returns every path of the body once, and each iteration of a quantifier without an
// upper bound adds an edge. A bounded pattern is searched as any other, unless an iteration of it may
// add no edge. So is SHORTEST k GROUP, which keeps the walks of the k least numbers of edges of each
// pair
bool shortest_lengths(const PathMode& selector)
{
    auto over = [&](std::unique_ptr<Op> body, uint64_t lower = 1, std::optional<uint64_t> upper = {}) {
        auto quantifier = std::make_unique<OpRepetition>(group(std::move(body)), lower, upper);
        return Query { sequence(linear({ "a" }), std::move(quantifier), linear({ "b" })), selector };
    };
    auto one = [](const std::string& e) {
        return sequence(linear({ "x", e, "y" }));
    };

    bool error = differs("one or more", over(one("e")), "searched" + PLAIN);
    error |= differs("zero or more", over(one("e"), 0), "searched" + PLAIN);
    error |= differs("one to three", over(one("e"), 1, 3), "searched" + PLAIN);
    // (-[e]-> | -[f]->()-[g]->)+ : each branch names a variable that nothing else names
    error |= differs(
        "branches told apart",
        over(either(one("e"), sequence(linear({ "x", "f", "z", "g", "y" })))),
        "searched" + PLAIN
    );
    // (-[]-> | -[]->)+ : an edge that both branches match is one path, which the quantifier returns
    // once and a search would reach twice
    error |= differs("branches not told apart", over(either(one(".e"), one(".f"))), "listed" + PLAIN);
    // ((-[e]->)+ -[f]->)+ : the step of the outer quantifier runs the inner with its own iterators
    error |= differs(
        "a quantifier inside another",
        over(sequence(plus("x", "e", "z"), linear({ "w", "f", "y" }))),
        "listed" + PLAIN
    );
    // (-[e]-> | ())+ : an iteration may add no edge
    error |= differs(
        "an iteration with no edge",
        over(either(one("e"), sequence(linear({ "x" })))),
        "listed" + PLAIN
    );
    // MATCH ALL SHORTEST ((-[e]->)+ | -[f]->) (b): a union that starts the path is read whole, in one
    // step. Not after a node
    auto quantifier_or_edge = [] {
        return group(either(sequence(plus("x", "e", "y")), sequence(linear({ "u", "f", "w" }))));
    };
    error |= differs(
        "a union that starts the path",
        { sequence(quantifier_or_edge(), linear({ "b" })), selector },
        "listed; first: none; last variable: ?b"
    );
    error |= differs(
        "a union after a node",
        { sequence(linear({ "a" }), quantifier_or_edge(), linear({ "b" })), selector },
        "searched" + PLAIN
    );
    // MATCH COLLAPSE ALL SHORTEST (a) ( -[e]-> )+ (b): an iteration shares its edge with the one
    // before, and so adds none. Not with two edges
    error |= differs("one edge, shared", over(sequence(collapsed({ "e" }))), "listed" + PLAIN);
    error |= differs("two edges, one shared", over(sequence(collapsed({ "e", "f" }))), "searched" + PLAIN);
    // MATCH ALL SHORTEST (a) (-[e]->)+ ((n)){2,3} (b): an iteration of the second quantifier adds no
    // edge, so a path ends it after two iterations and after three. So it does with ((n) | -[f]->){2},
    // after a node and an edge in either order. The planner drops the copies
    auto then = [&](std::unique_ptr<Op> body, uint64_t lower, uint64_t upper) {
        auto bounded = std::make_unique<OpRepetition>(group(std::move(body)), lower, upper);
        return Query { sequence(linear({ "a" }), plus("u", "e", "w"), std::move(bounded), linear({ "b" })),
                       selector };
    };
    auto node = [] {
        return sequence(linear({ "n" }));
    };
    error |= differs("then a node two or three times", then(node(), 2, 3), "searched" + PLAIN);
    error |= differs(
        "then a node or an edge, twice",
        then(either(node(), one("f")), 2, 2),
        "searched" + PLAIN
    );
    // MATCH ALL SHORTEST (a) ((n)){2,3} (b): every quantifier has an upper bound, so the iterators
    // list the walks, each once
    error |= differs("a node two or three times, alone", over(node(), 2, 3), "listed" + PLAIN);
    // MATCH ALL SHORTEST ((a) (-[e]->)+ (b) WHERE ...): a quantifier under a WHERE is part of a step,
    // which ANY SHORTEST may search
    auto under_where = [] {
        return sequence(where(group(sequence(linear({ "a" }), plus("x", "e", "y"), linear({ "b" }))), "c"));
    };
    error |= differs("under a WHERE", { under_where(), selector }, "listed" + PLAIN);
    error |= differs(
        "ANY SHORTEST under a WHERE",
        { under_where(), mode(PathMode::ANY_SHORTEST) },
        "searched" + PLAIN
    );
    // MATCH ALL SHORTEST (a)-[e]->(m) (-[f]->)+ (b WHERE ...): as under ANY, a condition over the
    // pattern may read its two ends, but not m
    auto ends_read = reading(with_inner_node(), { "a", "b" });
    ends_read.mode = selector;
    error |= differs("the two ends", std::move(ends_read), "searched" + INNER);
    auto inner_read = reading(with_inner_node(), { "b", "m" });
    inner_read.mode = selector;
    error |= differs("an inner node", std::move(inner_read), "listed" + INNER);
    return error;
}

bool all_shortest()
{
    return shortest_lengths(mode(PathMode::ALL_SHORTEST));
}

bool shortest_groups()
{
    return shortest_lengths(paths(PathMode::SHORTEST_GROUP_COUNT, 2));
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
    tests.push_back(&by_element);
    tests.push_back(&iterations_alike);
    tests.push_back(&all_shortest);
    tests.push_back(&shortest_groups);

    auto error = false;

    for (auto& test_func : tests) {
        if (test_func()) {
            error = true;
        }
    }

    return error;
}
