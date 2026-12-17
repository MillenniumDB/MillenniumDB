#include "comparisons.h"

#include <algorithm>
#include <cassert>
#include <cmath>

#include "graph_models/gql/conversions.h"
#include "graph_models/gql/gql_model.h"
#include "graph_models/inliner.h"
#include "query/query_context.h"
#include "system/string_manager.h"
#include "system/tmp_manager.h"

using namespace GQL;

// Whether oid is a float or a double that is NaN, or a list that holds one at any depth
static bool has_nan(ObjectId oid)
{
    switch (GQL_OID::get_generic_sub_type(oid)) {
    case GQL_OID::GenericSubType::FLOAT:
        return std::isnan(Conversions::unpack_float(oid));
    case GQL_OID::GenericSubType::DOUBLE:
        return std::isnan(Conversions::unpack_double(oid));
    default:
        break;
    }
    if (GQL_OID::get_generic_type(oid) == GQL_OID::GenericType::LIST) {
        const auto list = Conversions::unpack_list(oid);
        return std::any_of(list.begin(), list.end(), has_nan);
    }
    return false;
}

// returns negative number if lhs < rhs,
// returns 0 if lhs == rhs
// returns positive number if lhs > rhs
// For operators use Normal mode (default).
// For expressions use Strict mode.
template<Comparisons::Mode mode, bool null_first>
int64_t Comparisons::_compare(ObjectId lhs_oid, ObjectId rhs_oid, bool* error, bool* unordered)
{
    if constexpr (mode == Comparisons::Mode::Strict) {
        assert(error != nullptr && unordered != nullptr);
        *error = false;
        *unordered = false;

        // in an expression, a comparison with null is null: nulls only have an order for sorting
        if (lhs_oid.is_null() || rhs_oid.is_null()) {
            *error = true;
            return 0;
        }
    }

    if (lhs_oid == rhs_oid) {
        if constexpr (mode == Comparisons::Mode::Strict) {
            // NaN is unordered even with itself, and so is a list that holds one
            *unordered = has_nan(lhs_oid);
        }
        return 0;
    }
    if (null_first) {
        if (lhs_oid.is_null()) {
            return -1;
        } else if (rhs_oid.is_null()) {
            return 1;
        }
    } else {
        if (lhs_oid.is_null()) {
            return 1;
        } else if (rhs_oid.is_null()) {
            return -1;
        }
    }

    auto lhs_gen_t = GQL_OID::get_generic_type(lhs_oid);
    auto rhs_gen_t = GQL_OID::get_generic_type(rhs_oid);

    if (lhs_gen_t != rhs_gen_t) {
        if constexpr (mode == Comparisons::Mode::Strict) {
            *error = true;
            return 0;
        } else {
            return static_cast<int64_t>(lhs_gen_t) - static_cast<int64_t>(rhs_gen_t);
        }
    }

    switch (lhs_gen_t) {
    case GQL_OID::GenericType::STRING: {
        auto lhs_buffer = get_query_ctx().get_buffer1();
        auto rhs_buffer = get_query_ctx().get_buffer2();

        auto lhs_size = Conversions::print_string(lhs_oid, lhs_buffer);
        auto rhs_size = Conversions::print_string(rhs_oid, rhs_buffer);

        return StringManager::compare(lhs_buffer, rhs_buffer, lhs_size, rhs_size);
    }
    case GQL_OID::GenericType::NUMERIC: {
        // NaN has a place in the order: after every other number, and equal to any NaN. For the
        // operators it is unordered: neither less than, equal to nor greater than any number, so
        // they answer false, as `=` does
        const auto compare_floating = [&](auto lhs, auto rhs) -> int64_t {
            const bool lhs_nan = std::isnan(lhs);
            const bool rhs_nan = std::isnan(rhs);
            if (lhs_nan || rhs_nan) {
                if constexpr (mode == Comparisons::Mode::Strict) {
                    *unordered = true;
                    return 0;
                } else {
                    return static_cast<int64_t>(lhs_nan) - static_cast<int64_t>(rhs_nan);
                }
            }
            if (lhs == rhs) {
                return 0;
            }
            return lhs < rhs ? -1 : 1;
        };
        auto lhs_sub_t = lhs_oid.get_sub_type();
        auto rhs_sub_t = rhs_oid.get_sub_type();
        // Integer optimization
        if (lhs_sub_t == ObjectId::MASK_INT && rhs_sub_t == ObjectId::MASK_INT) {
            return static_cast<int64_t>(lhs_oid.id) - static_cast<int64_t>(rhs_oid.id);
        }

        auto optype = Conversions::calculate_optype(lhs_oid, rhs_oid);

        switch (optype) {
        case Conversions::OpType::INTEGER: {
            throw LogicException("This should have been handled by the Integer optimization.");
        }
        case Conversions::OpType::DECIMAL: {
            auto lhs = Conversions::to_decimal(lhs_oid);
            auto rhs = Conversions::to_decimal(rhs_oid);
            if (lhs == rhs) {
                return 0;
            } else if (lhs < rhs) {
                return -1;
            } else {
                return 1;
            }
        }
        case Conversions::OpType::FLOAT: {
            // not a subtraction cast to an integer, which overflows for big floats
            return compare_floating(Conversions::to_float(lhs_oid), Conversions::to_float(rhs_oid));
        }
        case Conversions::OpType::DOUBLE: {
            return compare_floating(Conversions::to_double(lhs_oid), Conversions::to_double(rhs_oid));
        }
        default:
            throw LogicException("This should never happen");
        }
    }
    case GQL_OID::GenericType::DATE: {
        DateTime lhs_dt(lhs_oid);
        DateTime rhs_dt(rhs_oid);

        if constexpr (mode == Comparisons::Mode::Strict) {
            return lhs_dt.compare<DateTimeComparisonMode::Strict>(rhs_dt, error);
        } else if constexpr (mode == Comparisons::Mode::Normal) {
            return lhs_dt.compare<DateTimeComparisonMode::Normal>(rhs_dt, error);
        }
    }
    case GQL_OID::GenericType::BOOL: {
        return static_cast<int64_t>(lhs_oid.id & 1) - static_cast<int64_t>(rhs_oid.id & 1);
    }
    case GQL_OID::GenericType::PATH: {
        // By the first node, edge or direction that differs, and a path before a longer one that
        // starts with it. Not by id: the id of a path is the order the query built it in, which
        // changes with what else the query builds
        const std::vector<ObjectId> lhs_path = Conversions::unpack_path(lhs_oid);
        const std::vector<ObjectId> rhs_path = Conversions::unpack_path(rhs_oid);

        for (size_t i = 0; i < lhs_path.size() && i < rhs_path.size(); i++) {
            if (lhs_path[i] != rhs_path[i]) {
                return lhs_path[i].id < rhs_path[i].id ? -1 : 1;
            }
        }
        return static_cast<int64_t>(lhs_path.size()) - static_cast<int64_t>(rhs_path.size());
    }
    case GQL_OID::GenericType::LIST: {
        // By the first element that differs, and a list before a longer one that starts with it.
        // Not by id, for the same reason as a path
        const std::vector<ObjectId> lhs_list = Conversions::unpack_list(lhs_oid);
        const std::vector<ObjectId> rhs_list = Conversions::unpack_list(rhs_oid);

        for (size_t i = 0; i < lhs_list.size() && i < rhs_list.size(); i++) {
            const auto cmp = _compare<mode, null_first>(lhs_list[i], rhs_list[i], error, unordered);
            if constexpr (mode == Comparisons::Mode::Strict) {
                // a null, a value that cannot be compared or a NaN decides, as the first difference
                if (*error || *unordered) {
                    return 0;
                }
            }
            if (cmp != 0) {
                return cmp;
            }
        }
        if (lhs_list.size() != rhs_list.size()) {
            return static_cast<int64_t>(lhs_list.size()) - static_cast<int64_t>(rhs_list.size());
        }
        // Elements that compare as equal and are not the same value, such as 1 and 1.0: the lists
        // stay two lists, as they are for =
        for (size_t i = 0; i < lhs_list.size(); i++) {
            if (lhs_list[i] != rhs_list[i]) {
                return lhs_list[i].id < rhs_list[i].id ? -1 : 1;
            }
        }
        return 0;
    }
    case GQL_OID::GenericType::DICTIONARY: {
        std::unique_ptr<Dictionary> lhs_dict = Common::Conversions::unpack_dictionary(lhs_oid);
        std::unique_ptr<Dictionary> rhs_dict = Common::Conversions::unpack_dictionary(rhs_oid);
        Dictionary& lhs(*lhs_dict);
        Dictionary& rhs(*rhs_dict);
        if (lhs == rhs) {
            return 0;
        } else {
            return static_cast<int64_t>(lhs_oid.id & ObjectId::VALUE_MASK)
                 - static_cast<int64_t>(rhs_oid.id & ObjectId::VALUE_MASK);
        }
    }
    default: {
        return static_cast<int64_t>(lhs_oid.id & ObjectId::VALUE_MASK)
             - static_cast<int64_t>(rhs_oid.id & ObjectId::VALUE_MASK);
    }
    }
}

template int64_t Comparisons::_compare<Comparisons::Mode::Normal, true>(ObjectId, ObjectId, bool*, bool*);
template int64_t Comparisons::_compare<Comparisons::Mode::Strict, true>(ObjectId, ObjectId, bool*, bool*);
template int64_t Comparisons::_compare<Comparisons::Mode::Normal, false>(ObjectId, ObjectId, bool*, bool*);
