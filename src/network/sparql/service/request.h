#pragma once

#include <string>

#include "network/sparql/service/response_parser.h"

namespace SPARQL {

struct ServiceUrl {
    bool https;

    // Hostname or IP literal (without brackets or port)
    std::string host;

    // Numeric port string (e.g. "443", "80", "8080")
    std::string port;

    // HTTP request target (always starts with '/')
    std::string target;

    // HTTP Host header value (includes non-default :port / [ipv6])
    std::string host_header;
};

ServiceUrl parse_service_url(const std::string& iri);

int send_service_request(
    const ServiceUrl& url,
    const std::string& body,
    std::string& response,
    Format& format
);

} // namespace SPARQL
