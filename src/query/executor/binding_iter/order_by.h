#pragma once

#include <memory>
#include <set>
#include <vector>

#include "graph_models/object_id.h"
#include "query/executor/binding_iter.h"
#include "storage/file_id.h"
#include "storage/tuple_collection/tuple_collection.h"

class OrderBy : public BindingIter {
public:
    OrderBy(
        std::unique_ptr<BindingIter> child_iter,
        std::set<VarId>&& saved_vars,
        std::vector<VarId>&& order_vars,
        std::vector<bool>&& ascending,
        int64_t (*_compare)(ObjectId, ObjectId)
    );

    // With a comparison for each order var: a GQL sort key places its NULLs by itself
    OrderBy(
        std::unique_ptr<BindingIter> child_iter,
        std::set<VarId>&& saved_vars,
        std::vector<VarId>&& order_vars,
        std::vector<bool>&& ascending,
        std::vector<int64_t (*)(ObjectId, ObjectId)>&& compare_of_var
    );

    OrderBy(const OrderBy&) = delete;

    ~OrderBy();

    void _begin(Binding& parent_binding) override;

    void _reset() override;

    bool _next() override;

    void assign_nulls() override;

    void print(std::ostream& os, int indent, bool stats) const override;

    std::unique_ptr<BindingIter> child_iter;

    OrderInfo order_info;

    static int64_t internal_compare(ObjectId lhs, ObjectId rhs) {
        return (lhs.id > rhs.id) - (lhs.id < rhs.id);
    }

private:
    // what both constructors build: compare_of_var is empty or has one comparison for each order var
    OrderBy(
        std::unique_ptr<BindingIter> child_iter,
        std::set<VarId>&& saved_vars,
        std::vector<VarId>&& order_vars,
        std::vector<bool>&& ascending,
        int64_t (*_compare)(ObjectId, ObjectId),
        std::vector<int64_t (*)(ObjectId, ObjectId)>&& compare_of_var
    );

    const TmpFileId first_file_id;

    const TmpFileId second_file_id;

    std::unique_ptr<TupleCollectionPage> run;

    const TmpFileId* output_file_id;

    Binding* parent_binding;

    uint_fast32_t total_pages = 0;

    uint_fast32_t current_page = 0;

    uint64_t page_position = 0;

    int64_t (*compare)(ObjectId, ObjectId);

    std::unique_ptr<TupleCollectionPage> get_run(PPage& run_page);

    void merge_sort();
};
