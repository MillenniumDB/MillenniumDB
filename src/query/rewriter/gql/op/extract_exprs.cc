#include "extract_exprs.h"

#include "query/parser/expr/gql/expr_and.h"

namespace GQL {

void ExtractExprs::visit(OpQueryStatements& op_statements)
{
    std::vector<std::unique_ptr<Op>> new_patterns;
    for (auto& op : op_statements.ops) {
        op->accept_visitor(*this);
        new_patterns.push_back(std::move(tmp));
    }
    tmp = std::make_unique<OpQueryStatements>(std::move(new_patterns));
}

void ExtractExprs::visit(OpReturn& op_return)
{
    op_return.op->accept_visitor(*this);
    tmp = std::make_unique<OpReturn>(
        std::move(tmp),
        std::move(op_return.return_items),
        op_return.distinct,
        std::move(op_return.op_order_by)
    );
}

void ExtractExprs::visit(OpGroupBy& op_group_by)
{
    op_group_by.op->accept_visitor(*this);
    tmp = std::make_unique<OpGroupBy>(std::move(tmp), std::move(op_group_by.exprs));
}

void ExtractExprs::visit(OpOrderBy& op_order_by)
{
    tmp = std::make_unique<OpOrderBy>(
        std::move(op_order_by.items),
        std::move(op_order_by.ascending_order),
        std::move(op_order_by.null_order),
        op_order_by.offset,
        op_order_by.limit
    );
}

void ExtractExprs::visit(OpGraphPatternList& op_graph_pattern_list)
{
    std::vector<std::unique_ptr<Op>> new_patterns;
    for (auto& pattern : op_graph_pattern_list.patterns) {
        pattern->accept_visitor(*this);
        new_patterns.push_back(std::move(tmp));
    }
    tmp = std::make_unique<OpGraphPatternList>(std::move(new_patterns));
}

void ExtractExprs::visit(OpGraphPattern& op_graph_pattern)
{
    bool this_is_first_gp = !graph_pattern_visited;

    graph_pattern_visited = true;
    op_graph_pattern.op->accept_visitor(*this);
    graph_pattern_visited = !this_is_first_gp;

    tmp = std::make_unique<OpGraphPattern>(
        std::move(tmp),
        op_graph_pattern.mode,
        op_graph_pattern.path_var_id
    );

    if (this_is_first_gp && !tmp_exprs.empty()) {
        tmp = std::make_unique<OpWhere>(std::move(tmp), std::move(tmp_exprs));
    }
}

namespace {

// The nodes and edges of op that expr reads, if none is a list and expr reads nothing else. A
// property x.key, an end x.SOURCE() and its property x.SOURCE().key are variables named after x
std::set<VarId> elements_read(const Op& op, const Expr& expr)
{
    std::map<std::string, VarId> elements;
    for (auto& [var, type] : op.get_var_types()) {
        if (type.is_singleton() && !type.is_group()) {
            elements.emplace(get_query_ctx().get_var_name(var), var);
        }
    }
    std::set<VarId> read;
    for (auto var : expr.get_all_vars()) {
        const auto& name = get_query_ctx().get_var_name(var);
        // the name of an internal variable starts with a dot
        auto element = elements.find(name.substr(0, name.find('.', 1)));
        if (element == elements.end()) {
            return {};
        }
        read.insert(element->second);
    }
    return read;
}

// The node a pattern starts with, unless it is inside a quantifier, a union or a parenthesized part
const OpNode* first_node(const OpGraphPattern& graph_pattern)
{
    // the body is under the conditions written in its nodes and edges, if it has any
    const Op* body = graph_pattern.op.get();
    if (auto where = dynamic_cast<const OpWhere*>(body)) {
        body = where->op.get();
    }
    auto basic_graph_pattern = dynamic_cast<const OpBasicGraphPattern*>(body);
    if (basic_graph_pattern == nullptr || basic_graph_pattern->patterns.empty()) {
        return nullptr;
    }
    auto linear_pattern = dynamic_cast<const OpLinearPattern*>(basic_graph_pattern->patterns.front().get());
    if (linear_pattern == nullptr || linear_pattern->patterns.empty()) {
        return nullptr;
    }
    return dynamic_cast<const OpNode*>(linear_pattern->patterns.front().get());
}

// What remains of expr once each condition of its conjunction that reads only the first node of a
// pattern that keeps some paths of each pair has gone into that pattern, as if written in the node
std::unique_ptr<Expr> move_to_first_nodes(std::unique_ptr<Expr> expr, OpGraphPatternList& pattern_list)
{
    if (auto conjunction = dynamic_cast<ExprAnd*>(expr.get())) {
        std::vector<std::unique_ptr<Expr>> remains;
        for (auto& condition : conjunction->exprs) {
            if (auto rest = move_to_first_nodes(std::move(condition), pattern_list)) {
                remains.push_back(std::move(rest));
            }
        }
        if (remains.size() > 1) {
            return std::make_unique<ExprAnd>(std::move(remains));
        }
        return remains.empty() ? nullptr : std::move(remains[0]);
    }
    for (auto& pattern : pattern_list.patterns) {
        auto graph_pattern = dynamic_cast<OpGraphPattern*>(pattern.get());
        if (graph_pattern == nullptr || !graph_pattern->mode.selects_per_pair()) {
            continue;
        }
        auto node = first_node(*graph_pattern);
        if (node == nullptr || elements_read(*graph_pattern, *expr) != std::set<VarId> { node->id }) {
            continue;
        }
        // the parser puts the condition of a node in the WHERE over the body of the pattern
        if (auto where = dynamic_cast<OpWhere*>(graph_pattern->op.get())) {
            where->exprs.push_back(std::move(expr));
        } else {
            std::vector<std::unique_ptr<Expr>> exprs;
            exprs.push_back(std::move(expr));
            graph_pattern->op = std::make_unique<OpWhere>(std::move(graph_pattern->op), std::move(exprs));
        }
        return nullptr;
    }
    return expr;
}

} // namespace

void ExtractExprs::visit(OpWhere& op_filter)
{
    // A condition of the WHERE of a MATCH on the first node of a pattern that keeps some paths of
    // each pair holds for every path of a pair or for none. In the node, it limits the starts
    if (auto pattern_list = dynamic_cast<OpGraphPatternList*>(op_filter.op.get())) {
        std::vector<std::unique_ptr<Expr>> exprs;
        for (auto& expr : op_filter.exprs) {
            if (auto rest = move_to_first_nodes(std::move(expr), *pattern_list)) {
                exprs.push_back(std::move(rest));
            }
        }
        op_filter.exprs = std::move(exprs);
    }

    op_filter.op->accept_visitor(*this);

    // A WHERE inside a quantifier or a union branch is evaluated there: per iteration or branch
    if (!graph_pattern_visited || repetition_depth > 0 || union_depth > 0) {
        tmp = std::make_unique<OpWhere>(std::move(tmp), std::move(op_filter.exprs));
        return;
    }

    // Elsewhere a condition stays where it is written when it reads only its own part: the nodes
    // and edges of a parenthesized part, or the node or edge of an element pattern, in its linear
    // pattern. The rest go to the WHERE of the whole pattern, where a group variable is a list
    std::vector<std::unique_ptr<Op>*> parts;
    auto element_patterns = dynamic_cast<OpBasicGraphPattern*>(tmp.get());
    if (element_patterns == nullptr) {
        parts.push_back(&tmp);
    } else {
        for (auto& pattern : element_patterns->patterns) {
            if (dynamic_cast<OpLinearPattern*>(pattern.get()) != nullptr) {
                parts.push_back(&pattern);
            }
        }
    }
    std::vector<std::vector<std::unique_ptr<Expr>>> part_exprs(parts.size());

    for (auto& expr : op_filter.exprs) {
        size_t i = 0;
        for (; i < parts.size(); i++) {
            auto read = elements_read(**parts[i], *expr);
            // element patterns share one WHERE: one that reads two elements reads another part
            if (read.size() == 1 || (!read.empty() && element_patterns == nullptr)) {
                break;
            }
        }
        if (i < parts.size()) {
            part_exprs[i].push_back(std::move(expr));
        } else {
            tmp_exprs.push_back(std::move(expr));
        }
    }

    for (size_t i = 0; i < parts.size(); i++) {
        if (!part_exprs[i].empty()) {
            *parts[i] = std::make_unique<OpWhere>(std::move(*parts[i]), std::move(part_exprs[i]));
        }
    }
}

void ExtractExprs::visit(OpBasicGraphPattern& op_basic_graph_pattern)
{
    std::vector<std::unique_ptr<Op>> new_patterns;

    for (auto& pattern : op_basic_graph_pattern.patterns) {
        pattern->accept_visitor(*this);
        new_patterns.push_back(std::move(tmp));
    }

    tmp = std::make_unique<OpBasicGraphPattern>(std::move(new_patterns));
}

void ExtractExprs::visit(OpPathUnion& op_path_union)
{
    std::vector<std::unique_ptr<Op>> new_patterns;

    union_depth++;
    for (auto& pattern : op_path_union.op_list) {
        pattern->accept_visitor(*this);
        new_patterns.push_back(std::move(tmp));
    }
    union_depth--;
    tmp = std::make_unique<OpPathUnion>(std::move(new_patterns));
}

void ExtractExprs::visit(OpRepetition& op_repetition)
{
    repetition_depth++;
    op_repetition.op->accept_visitor(*this);
    repetition_depth--;
    tmp = std::make_unique<OpRepetition>(std::move(tmp), op_repetition.lower, op_repetition.upper);
}

void ExtractExprs::visit(OpLinearPattern& op)
{
    auto new_op = std::make_unique<OpLinearPattern>(std::move(op.patterns));
    new_op->labels = op.labels;
    new_op->properties = op.properties;
    tmp = std::move(new_op);
}

void ExtractExprs::visit(OpNode& op)
{
    tmp = std::make_unique<OpNode>(op);
}

void ExtractExprs::visit(OpEdge& op)
{
    tmp = std::make_unique<OpEdge>(op);
}

void ExtractExprs::visit(OpLet& op_let)
{
    tmp = std::make_unique<OpLet>(std::move(op_let.items));
}

void ExtractExprs::visit(OpFilter& op)
{
    tmp = std::make_unique<OpFilter>(std::move(op.exprs));
}

void ExtractExprs::visit(OpUnitTable& op)
{
    tmp = std::make_unique<OpUnitTable>(op);
}

void ExtractExprs::visit(OpEmpty& op)
{
    tmp = std::make_unique<OpEmpty>(op);
}

} // namespace GQL
