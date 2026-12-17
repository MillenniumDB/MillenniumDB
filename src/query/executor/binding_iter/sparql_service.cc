#include "sparql_service.h"

#include <string>

#include "query/exceptions.h"
#include "query/query_context.h"

void SparqlService::_begin(Binding& _parent_binding)
{
    first_next = true;
    failed = false;
    silent_returned = false;
    parent_binding = &_parent_binding;
}

bool SparqlService::_next()
{
    if (__atomic_load_n(&get_query_ctx().thread_info.interruption_requested, __ATOMIC_RELAXED)) {
        throw InterruptedException();
    }

    if (failed) {
        if (!silent_returned) {
            assign_unfixed_nulls();
            silent_returned = true;
            return true;
        }
        return false;
    }

    try {
        if (first_next) {
            first_next = false;
            network_requests++;
            response_parser.begin(*parent_binding);
            return response_parser.next();
        } else {
            return response_parser.next();
        }
    } catch (const InterruptedException&) {
        throw;
    } catch (const std::exception& e) { // Catches boost/asio, property_tree and tokenizer errors
        if (silent) {
            assign_unfixed_nulls(); // Preserve parent fixed bindings; leave new vars unbound
            failed = true;
            silent_returned = true;
            return true;
        } else {
            throw QueryExecutionException(e.what());
        }
    }
}

void SparqlService::_reset()
{
    // if there are fixed join vars we have to consume the API in next
    if (fixed_join_vars.size() != 0) {
        first_next = true;
        failed = false;
        silent_returned = false;
    } else if (failed) {
        silent_returned = false;
    } else if (!first_next) {
        try {
            // else reset, response_parser.service is an iri so does not consume again
            response_parser.reset();
        } catch (const InterruptedException&) {
            throw;
        } catch (std::exception const& e) {
            if (silent) {
                failed = true;
                silent_returned = false;
            } else {
                throw QueryExecutionException(e.what());
            }
        }
    }
}

void SparqlService::assign_nulls()
{
    for (auto var_id : response_parser.scope_vars) {
        parent_binding->add(var_id, ObjectId::get_null());
    }
}

void SparqlService::assign_unfixed_nulls()
{
    for (auto var_id : response_parser.scope_vars) {
        if (fixed_vars.find(var_id) == fixed_vars.end()) {
            parent_binding->add(var_id, ObjectId::get_null());
        }
    }
}

void SparqlService::print(std::ostream& os, int indent, bool stats) const
{
    if (stats) {
        os << std::string(indent, ' ') << "[begin: " << stat_begin << " next: " << stat_next
           << " reset: " << stat_reset << " results: " << results << " requests: " << network_requests
           << ", total_request_time: " << response_parser.request_duration.count()
           << " ms, total_parse_time: " << response_parser.parse_duration.count() << " ms]\n";
    }

    os << std::string(indent, ' ') << "SparqlService(";
    if (silent)
        os << "SILENT ";
    if (std::holds_alternative<VarId>(response_parser.var_or_iri)) {
        auto service_id = std::get<VarId>(response_parser.var_or_iri);
        os << service_id;
    } else {
        os << '<' << std::get<std::string>(response_parser.var_or_iri) << '>';
    }

    if (scope_vars.size() > 0) {
        os << ", scope: ";
        auto first = true;
        for (auto var : scope_vars) {
            if (first)
                first = false;
            else
                os << ", ";
            os << var;
        }
    }

    if (fixed_vars.size() > 0) {
        os << ", fixed:";
        auto first = true;
        for (auto var : fixed_vars) {
            if (first)
                first = false;
            else
                os << ", ";
            os << var;
        }
    }

    if (fixed_join_vars.size() > 0) {
        os << ", fixed_join:";
        auto first = true;
        for (auto var : fixed_join_vars) {
            if (first)
                first = false;
            else
                os << ", ";
            os << var;
        }
    }

    os << ")\n";

    os << std::string(indent, ' ');

    const int line_indent = indent > 4 ? indent - 4 : 0;
    auto last_char_newline = false;
    for (auto& cha : response_parser.query) {
        if (cha != '\r')
            os << cha;
        if (cha == '\n') {
            os << std::string(line_indent, ' ');
            last_char_newline = true;
        } else {
            last_char_newline = false;
        }
    }

    if (!last_char_newline) {
        os << '\n';
    }
}
