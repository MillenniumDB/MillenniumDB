#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "network/sparql/service/request.h"
#include "query/executor/binding_iter/sparql_service.h"
#include "query/parser/op/sparql/op_service.h"
#include "query/parser/op/sparql/op_unit_table.h"

typedef bool TestFunction();

bool test_parse_service_url_valid()
{
    struct Case {
        std::string iri;
        bool https;
        std::string host;
        std::string port;
        std::string target;
        std::string host_header;
    };

    const std::vector<Case> cases = {
        {                 "https://query.wikidata.org/sparql",
         true, "query.wikidata.org",
         "443",              "/sparql",
         "query.wikidata.org"                                                                                                               },
        {                      "http://localhost:1234/sparql", false,          "localhost", "1234",              "/sparql", "localhost:1234" },
        { "https://example.org:8443/endpoint?timeout=10#frag",
         true,        "example.org",
         "8443", "/endpoint?timeout=10",
         "example.org:8443"                                                                                                                 },
        {                    "https://example.org:443/sparql",  true,        "example.org",  "443",              "/sparql",    "example.org" },
        {                      "http://example.org:80/sparql", false,        "example.org",   "80",              "/sparql",    "example.org" },
        {                               "https://example.org",  true,        "example.org",  "443",                    "/",    "example.org" },
        {                        "http://example.org?query=1", false,        "example.org",   "80",            "/?query=1",    "example.org" },
        {                          "http://[::1]:8080/sparql", false,                "::1", "8080",              "/sparql",     "[::1]:8080" },
        {                      "https://[2001:db8::1]/sparql",  true,        "2001:db8::1",  "443",              "/sparql",  "[2001:db8::1]" },
    };

    bool error = false;
    for (const auto& c : cases) {
        auto parsed = SPARQL::parse_service_url(c.iri);
        if (parsed.https != c.https || parsed.host != c.host || parsed.port != c.port
            || parsed.target != c.target || parsed.host_header != c.host_header)
        {
            std::cerr << "Mismatch for IRI: " << c.iri << "\n";
            error = true;
        }
    }
    return error;
}

bool test_parse_service_url_invalid()
{
    const std::vector<std::string> invalid_iris = {
        "ftp://example.org/sparql",
        "http://",
        "https:///sparql",
        "http://example.org:/sparql",
        "http://example.org:0/sparql",
        "http://example.org:70000/sparql",
        "http://example.org:abc/sparql",
        "http://[::1/sparql",
        "http://[]/sparql",
    };

    bool error = false;
    for (const auto& iri : invalid_iris) {
        bool threw = false;
        try {
            (void) SPARQL::parse_service_url(iri);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        if (!threw) {
            std::cerr << "Expected exception for invalid IRI: " << iri << "\n";
            error = true;
        }
    }
    return error;
}

bool test_service_print_small_indent()
{
    const std::string multiline_query = "{\n    ?s <http://example.org/p> ?o .\n  }";

    SparqlService service_iter(
        false,
        std::string(multiline_query),
        "",
        std::string("https://query.wikidata.org/sparql"),
        {},
        {},
        {}
    );

    SPARQL::OpService op_service(
        false,
        std::string("https://query.wikidata.org/sparql"),
        multiline_query,
        "",
        std::make_unique<SPARQL::OpUnitTable>()
    );

    for (int indent : { 0, 1, 2, 3, 4, 6 }) {
        std::ostringstream oss_iter;
        service_iter.print(oss_iter, indent, false);
        if (oss_iter.str().find("SparqlService(<https://query.wikidata.org/sparql>)") == std::string::npos) {
            std::cerr << "Unexpected SparqlService::print output for indent=" << indent << "\n";
            return true;
        }

        std::ostringstream oss_iter_stats;
        service_iter.print(oss_iter_stats, indent, true);
        if (oss_iter_stats.str().find(" requests: 0") == std::string::npos) {
            std::cerr << "Unexpected SparqlService::print stats output for indent=" << indent << "\n";
            return true;
        }

        std::ostringstream oss_op;
        op_service.print_to_ostream(oss_op, indent);
        if (oss_op.str().find("OpService(<https://query.wikidata.org/sparql>)") == std::string::npos) {
            std::cerr << "Unexpected OpService::print_to_ostream output for indent=" << indent << "\n";
            return true;
        }
    }

    return false;
}

int main()
{
    std::vector<TestFunction*> tests = {
        &test_parse_service_url_valid,
        &test_parse_service_url_invalid,
        &test_service_print_small_indent,
    };

    bool error = false;
    for (auto* test_func : tests) {
        if (test_func()) {
            error = true;
        }
    }

    return error ? 1 : 0;
}
