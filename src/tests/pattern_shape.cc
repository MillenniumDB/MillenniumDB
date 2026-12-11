#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "query/optimizer/property_graph_model/pattern_shape.h"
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

// The shapes of path patterns that PatternSearch searches. Each pattern is built as the rewriter
// leaves the query in its comment, and its positions and transitions are those that
// PatternAutomaton::from_tree takes from the planner's iterators for that query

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

std::unique_ptr<Op> node(const std::string& name)
{
    return std::make_unique<OpLinearPattern>(list(std::make_unique<OpNode>(var(name))));
}

// (from)-[edge]->(to)
std::unique_ptr<Op> edge(const std::string& from, const std::string& edge, const std::string& to)
{
    return std::make_unique<OpLinearPattern>(list(
        std::make_unique<OpNode>(var(from)),
        std::make_unique<OpEdge>(var(from), var(to), var(edge), var("." + edge), OpEdge::Directed),
        std::make_unique<OpNode>(var(to))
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

// ((x)-[e]->(y))
std::unique_ptr<Op> parenthesized(const std::string& x, const std::string& e, const std::string& y)
{
    return group(sequence(edge(x, e, y)));
}

std::unique_ptr<Op> loop(std::unique_ptr<Op> body, uint64_t lower, std::optional<uint64_t> upper)
{
    return std::make_unique<OpRepetition>(std::move(body), lower, upper);
}

std::unique_ptr<Op> plus(std::unique_ptr<Op> body)
{
    return loop(std::move(body), 1, std::nullopt);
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

bool differs(const std::string& test, std::unique_ptr<Op> path, bool split, const std::string& expected)
{
    OpGraphPattern pattern(std::move(path), PathMode());
    std::stringstream received;
    PatternShape::of(pattern, split).print(received);
    if (received.str() != expected) {
        std::cerr << test << ": received\n" << received.str() << "expected\n" << expected;
        return true;
    }
    return false;
}

// MATCH ANY ((a WHERE a.v > 1)-[e]->(m) (-[f]->){1,2}) (b): the part in parentheses goes on in the
// path, and the planner splits its first linear pattern at a; the rest of it is the first step
bool first_node()
{
    return differs(
        "first node",
        sequence(
            group(sequence(where(edge("a", "e", "m"), "c"), loop(parenthesized("x", "f", "y"), 1, 2))),
            node("b")
        ),
        true,
        "PatternShape(source: the first node of the linear pattern ?a ?e ?m)\n"
        "  PatternAutomaton(positions: 8, first: 0, last: 7)\n"
        "    loop 0: {1,2}\n"
        "    0: -> 1\n"
        "    1: -> 2 step 0\n"
        "    2: -> 3\n"
        "    3: -> 4 enters 0\n"
        "    4: -> 4 step 1 iterates 0, -> 5 exits 0\n"
        "    5: -> 6\n"
        "    6: -> 7 step 2\n"
        "  step 0: linear pattern ?a ?e ?m, after its first node, conditions: 1\n"
        "  step 1: linear pattern ?x ?f ?y\n"
        "  step 2: linear pattern ?b\n"
    );
}

// MATCH ANY ((a)-[e]->(m) WHERE e.w > 1) (-[f]->)+ (b): a part with a WHERE first is the source,
// read whole, even when its first linear pattern is split
bool where_first()
{
    return differs(
        "WHERE first",
        sequence(where(parenthesized("a", "e", "m"), "c"), plus(parenthesized("x", "f", "y")), node("b")),
        true,
        "PatternShape(source: the WHERE over a sequence of 1, read whole)\n"
        "  PatternAutomaton(positions: 6, first: 0, last: 5)\n"
        "    loop 0: {1,}\n"
        "    0: -> 1\n"
        "    1: -> 2 enters 0\n"
        "    2: -> 2 step 0 iterates 0, -> 3 exits 0\n"
        "    3: -> 4\n"
        "    4: -> 5 step 1\n"
        "  step 0: linear pattern ?x ?f ?y\n"
        "  step 1: linear pattern ?b\n"
    );
}

// A quantifier first, as visit(OpRepetition) plans it: the rewriter puts a node before it in
// every query, so only a pattern built by hand reaches this
bool quantifier_first()
{
    return differs(
        "quantifier first",
        sequence(loop(parenthesized("x", "e", "y"), 1, 2), node("b")),
        false,
        "PatternShape(source: a new node)\n"
        "  PatternAutomaton(positions: 6, first: 0, last: 5)\n"
        "    loop 0: {1,2}\n"
        "    0: -> 1\n"
        "    1: -> 2 enters 0\n"
        "    2: -> 2 step 0 iterates 0, -> 3 exits 0\n"
        "    3: -> 4\n"
        "    4: -> 5 step 1\n"
        "  step 0: linear pattern ?x ?e ?y\n"
        "  step 1: linear pattern ?b\n"
    );
}

// MATCH ANY (a) ( -[e]->(c) | -[f]->(c) ) ( -[g]-> | -[h]-> )+ (b): a union, and a loop whose body
// is a union, one opaque step
bool unions()
{
    return differs(
        "unions",
        sequence(
            node("a"),
            group(either(sequence(edge("p", "e", "c")), sequence(edge("q", "f", "c")))),
            plus(group(either(sequence(edge("r", "g", "s")), sequence(edge("t", "h", "u"))))),
            node("b")
        ),
        false,
        "PatternShape(source: the linear pattern ?a, read whole)\n"
        "  PatternAutomaton(positions: 12, first: 0, last: 11)\n"
        "    loop 0: {1,}\n"
        "    0: -> 1\n"
        "    1: -> 3, -> 5\n"
        "    2: -> 7\n"
        "    3: -> 4 step 0\n"
        "    4: -> 2\n"
        "    5: -> 6 step 1\n"
        "    6: -> 2\n"
        "    7: -> 8 enters 0\n"
        "    8: -> 8 step 2 iterates 0, -> 9 exits 0\n"
        "    9: -> 10\n"
        "    10: -> 11 step 3\n"
        "  step 0: linear pattern ?p ?e ?c\n"
        "  step 1: linear pattern ?q ?f ?c\n"
        "  step 2: union of 2\n"
        "  step 3: linear pattern ?b\n"
    );
}

// MATCH ANY (a) ((x)-[e]->(y) (-[f]->)+) ((v)-[g]->(w) WHERE g.w > 1)+
//                ((p)-[h]->(q) (-[i]->)+ WHERE h.w > 1) (b)
// A part in parentheses goes on in the sequence; a loop over one linear pattern under a WHERE is a
// step with the condition; a WHERE over two parts is one opaque step
bool parentheses()
{
    return differs(
        "parentheses",
        sequence(
            node("a"),
            group(sequence(edge("x", "e", "y"), plus(parenthesized("r", "f", "s")))),
            plus(where(parenthesized("v", "g", "w"), "c")),
            where(group(sequence(edge("p", "h", "q"), plus(parenthesized("t", "i", "u")))), "d"),
            node("b")
        ),
        false,
        "PatternShape(source: the linear pattern ?a, read whole)\n"
        "  PatternAutomaton(positions: 13, first: 0, last: 12)\n"
        "    loop 0: {1,}\n"
        "    loop 1: {1,}\n"
        "    0: -> 1\n"
        "    1: -> 2 step 0\n"
        "    2: -> 3\n"
        "    3: -> 4 enters 0\n"
        "    4: -> 4 step 1 iterates 0, -> 5 exits 0\n"
        "    5: -> 6\n"
        "    6: -> 7 enters 1\n"
        "    7: -> 7 step 2 iterates 1, -> 8 exits 1\n"
        "    8: -> 9\n"
        "    9: -> 10 step 3\n"
        "    10: -> 11\n"
        "    11: -> 12 step 4\n"
        "  step 0: linear pattern ?x ?e ?y\n"
        "  step 1: linear pattern ?r ?f ?s\n"
        "  step 2: linear pattern ?v ?g ?w, conditions: 1\n"
        "  step 3: WHERE over a sequence of 2\n"
        "  step 4: linear pattern ?b\n"
    );
}

int main()
{
    QueryContext ctx;
    QueryContext::set_query_ctx(&ctx);

    std::vector<TestFunction*> tests;

    tests.push_back(&first_node);
    tests.push_back(&where_first);
    tests.push_back(&quantifier_first);
    tests.push_back(&unions);
    tests.push_back(&parentheses);

    auto error = false;

    for (auto& test_func : tests) {
        if (test_func()) {
            error = true;
        }
    }

    return error;
}
