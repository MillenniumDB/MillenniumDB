#include "request.h"

#include <chrono>
#include <cstdint>
#include <limits>
#include <memory>
#include <regex>
#include <stdexcept>

#include <boost/asio/connect.hpp>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/host_name_verification.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/http/read.hpp>
#include <boost/beast/http/string_body.hpp>
#include <boost/beast/http/write.hpp>

#include "query/exceptions.h"
#include "query/query_context.h"
#include "system/system.h"

namespace beast = boost::beast;
namespace http = boost::beast::http;
namespace ssl = boost::asio::ssl;
using tcp = boost::asio::ip::tcp;

namespace {

void validate_port(const std::string& port)
{
    if (port.empty()) {
        throw std::runtime_error("Empty port in SERVICE IRI");
    }
    uint32_t port_num = 0;
    for (char c : port) {
        if (c < '0' || c > '9') {
            throw std::runtime_error("Invalid port in SERVICE IRI: " + port);
        }
        port_num = port_num * 10 + static_cast<uint32_t>(c - '0');
        if (port_num > 65535) {
            throw std::runtime_error("Port out of range in SERVICE IRI: " + port);
        }
    }
    if (port_num == 0) {
        throw std::runtime_error("Invalid port in SERVICE IRI: " + port);
    }
}

SPARQL::ServiceUrl resolve_redirect_url(const SPARQL::ServiceUrl& current, const std::string& location)
{
    if (location.compare(0, 7, "http://") == 0 || location.compare(0, 8, "https://") == 0) {
        return SPARQL::parse_service_url(location);
    }
    if (location.compare(0, 2, "//") == 0) {
        return SPARQL::parse_service_url((current.https ? "https:" : "http:") + location);
    }

    SPARQL::ServiceUrl next = current;
    auto hash_pos = location.find('#');
    std::string loc_path = hash_pos == std::string::npos ? location : location.substr(0, hash_pos);

    if (!loc_path.empty() && loc_path[0] == '/') {
        next.target = loc_path;
    } else {
        auto query_pos = current.target.find('?');
        std::string cur_path = query_pos == std::string::npos ? current.target
                                                              : current.target.substr(0, query_pos);
        auto last_slash = cur_path.rfind('/');
        std::string base_dir = last_slash == std::string::npos ? "/" : cur_path.substr(0, last_slash + 1);
        next.target = base_dir + loc_path;
    }
    return next;
}

inline bool is_interrupted()
{
    return __atomic_load_n(&get_query_ctx().thread_info.interruption_requested, __ATOMIC_RELAXED);
}

template<typename CancelFn>
void run_interruptible(boost::asio::io_context& ctx, const bool& done, CancelFn&& cancel_fn)
{
    while (!done) {
        if (is_interrupted()) {
            cancel_fn();
            ctx.run_for(std::chrono::milliseconds(50));
            ctx.stop();
            throw InterruptedException();
        }
        ctx.run_for(std::chrono::milliseconds(100));
    }
    ctx.restart();
}

} // namespace

SPARQL::ServiceUrl SPARQL::parse_service_url(const std::string& iri)
{
    ServiceUrl result;
    std::string rest;
    std::string default_port;

    if (iri.compare(0, 7, "http://") == 0) {
        result.https = false;
        default_port = "80";
        rest = iri.substr(7);
    } else if (iri.compare(0, 8, "https://") == 0) {
        result.https = true;
        default_port = "443";
        rest = iri.substr(8);
    } else {
        throw std::runtime_error("IRI scheme should be 'http://' or 'https://'");
    }

    auto hash_pos = rest.find('#');
    if (hash_pos != std::string::npos) {
        rest = rest.substr(0, hash_pos);
    }

    auto path_pos = rest.find_first_of("/?");
    std::string authority;
    if (path_pos == std::string::npos) {
        authority = rest;
        result.target = "/";
    } else {
        authority = rest.substr(0, path_pos);
        if (rest[path_pos] == '?') {
            result.target = "/" + rest.substr(path_pos);
        } else {
            result.target = rest.substr(path_pos);
        }
    }

    if (authority.empty()) {
        throw std::runtime_error("Empty host in SERVICE IRI");
    }

    if (authority[0] == '[') {
        auto close_bracket = authority.find(']');
        if (close_bracket == std::string::npos || close_bracket == 1) {
            throw std::runtime_error("Invalid IPv6 host in SERVICE IRI");
        }
        result.host = authority.substr(1, close_bracket - 1);
        if (close_bracket + 1 == authority.size()) {
            result.port = default_port;
        } else if (authority[close_bracket + 1] == ':') {
            result.port = authority.substr(close_bracket + 2);
            validate_port(result.port);
        } else {
            throw std::runtime_error("Invalid authority in SERVICE IRI");
        }
        result.host_header = (result.port != default_port) ? ("[" + result.host + "]:" + result.port)
                                                           : ("[" + result.host + "]");
    } else {
        auto colon_pos = authority.find(':');
        if (colon_pos != std::string::npos) {
            result.host = authority.substr(0, colon_pos);
            result.port = authority.substr(colon_pos + 1);
            validate_port(result.port);
        } else {
            result.host = authority;
            result.port = default_port;
        }
        if (result.host.empty()) {
            throw std::runtime_error("Empty host in SERVICE IRI");
        }
        result.host_header = (result.port != default_port) ? (result.host + ":" + result.port) : result.host;
    }

    return result;
}

// POST to API, overrides the response and format params
int SPARQL::send_service_request(
    const ServiceUrl& url,
    const std::string& body,
    std::string& response,
    Format& format
)
{
    constexpr int MAX_REDIRECTS = 5;
    ServiceUrl current_url = url;

    const std::string user_agent = "MillenniumDB/" + std::to_string(System::MAJOR_VER) + "."
                                 + std::to_string(System::MINOR_VER) + "." + std::to_string(System::PATCH_VER)
                                 + " (https://github.com/MillenniumDB/MillenniumDB)";

    try {
        for (int redirect_count = 0; redirect_count <= MAX_REDIRECTS; ++redirect_count) {
            int version = 11;
            http::verb method = http::verb::post;

            // Set up an HTTP request message
            http::request<http::string_body> request { method, current_url.target, version };
            request.keep_alive(false);
            request.set(http::field::host, current_url.host_header);
            request.set(http::field::user_agent, user_agent);
            request.set(http::field::content_type, "application/sparql-query");
            switch (format) {
            case Format::tsv: {
                request.set(http::field::accept, "text/tab-separated-values");
                break;
            }
            case Format::json: {
                request.set(http::field::accept, "application/sparql-results+json");
                break;
            }
            case Format::xml: {
                request.set(http::field::accept, "application/sparql-results+xml");
                break;
            }
            case Format::csv: {
                request.set(http::field::accept, "text/csv");
                break;
            }
            }
            request.body() = body;
            request.prepare_payload();

            beast::flat_buffer buffer; // This buffer is used for reading and must be persisted
            http::response_parser<http::string_body> parser; // Declare a container to hold the response
            parser.body_limit((std::numeric_limits<std::uint64_t>::max)());
            boost::asio::io_context ctx; // The io_context is required for all I/O

            // Resolve host
            tcp::resolver resolver { ctx };
            tcp::resolver::results_type resolve_results;
            beast::error_code op_ec;
            bool op_done = false;
            resolver.async_resolve(
                current_url.host,
                current_url.port,
                [&](const beast::error_code& ec, tcp::resolver::results_type res) {
                    op_ec = ec;
                    resolve_results = std::move(res);
                    op_done = true;
                }
            );
            run_interruptible(ctx, op_done, [&]() {
                resolver.cancel();
            });
            if (op_ec) {
                throw beast::system_error(op_ec);
            }

            if (current_url.https) {
                ssl::context ssl_ctx(ssl::context::tls_client);
                ssl_ctx.set_options(
                    ssl::context::default_workarounds | ssl::context::no_sslv2 | ssl::context::no_sslv3
                    | ssl::context::no_tlsv1 | ssl::context::no_tlsv1_1
                );
                ssl_ctx.set_default_verify_paths();
                ssl_ctx.set_verify_mode(ssl::context::verify_peer);

                tcp::socket socket { ctx };
                op_done = false;
                boost::asio::async_connect(
                    socket,
                    resolve_results,
                    [&](const beast::error_code& ec, const tcp::endpoint&) {
                        op_ec = ec;
                        op_done = true;
                    }
                );
                run_interruptible(ctx, op_done, [&]() {
                    beast::error_code ignore_ec;
                    socket.close(ignore_ec);
                });
                if (op_ec) {
                    throw beast::system_error(op_ec);
                }

                auto stream = std::make_unique<ssl::stream<tcp::socket>>(std::move(socket), ssl_ctx);
                stream->set_verify_callback(ssl::host_name_verification(current_url.host));

                // Set SNI for DNS hostnames (RFC 6066 disallows literal IP addresses in SNI)
                boost::system::error_code ip_ec;
                boost::asio::ip::make_address(current_url.host, ip_ec);
                if (ip_ec && !SSL_set_tlsext_host_name(stream->native_handle(), current_url.host.c_str())) {
                    beast::error_code sni_ec { static_cast<int>(::ERR_get_error()),
                                               boost::asio::error::get_ssl_category() };
                    throw beast::system_error(sni_ec);
                }

                auto close_ssl_socket = [&]() {
                    beast::error_code ignore_ec;
                    stream->lowest_layer().close(ignore_ec);
                };

                op_done = false;
                stream->async_handshake(
                    ssl::stream_base::handshake_type::client,
                    [&](const beast::error_code& ec) {
                        op_ec = ec;
                        op_done = true;
                    }
                );
                run_interruptible(ctx, op_done, close_ssl_socket);
                if (op_ec) {
                    throw beast::system_error(op_ec);
                }

                op_done = false;
                http::async_write(*stream, request, [&](const beast::error_code& ec, std::size_t) {
                    op_ec = ec;
                    op_done = true;
                });
                run_interruptible(ctx, op_done, close_ssl_socket);
                if (op_ec) {
                    throw beast::system_error(op_ec);
                }

                op_done = false;
                http::async_read(*stream, buffer, parser, [&](const beast::error_code& ec, std::size_t) {
                    op_ec = ec;
                    op_done = true;
                });
                run_interruptible(ctx, op_done, close_ssl_socket);
                if (op_ec) {
                    throw beast::system_error(op_ec);
                }

                // Request uses Connection: close and full HTTP response is already read;
                // close TCP directly instead of blocking on a TLS close_notify handshake.
                beast::error_code close_ec;
                stream->next_layer().close(close_ec);
            } else {
                beast::tcp_stream stream(ctx);
                auto close_tcp_socket = [&]() {
                    beast::error_code ignore_ec;
                    stream.socket().close(ignore_ec);
                };

                op_done = false;
                stream.async_connect(
                    resolve_results,
                    [&](const beast::error_code& ec, const tcp::resolver::results_type::endpoint_type&) {
                        op_ec = ec;
                        op_done = true;
                    }
                );
                run_interruptible(ctx, op_done, close_tcp_socket);
                if (op_ec) {
                    throw beast::system_error(op_ec);
                }

                op_done = false;
                http::async_write(stream, request, [&](const beast::error_code& ec, std::size_t) {
                    op_ec = ec;
                    op_done = true;
                });
                run_interruptible(ctx, op_done, close_tcp_socket);
                if (op_ec) {
                    throw beast::system_error(op_ec);
                }

                op_done = false;
                http::async_read(stream, buffer, parser, [&](const beast::error_code& ec, std::size_t) {
                    op_ec = ec;
                    op_done = true;
                });
                run_interruptible(ctx, op_done, close_tcp_socket);
                if (op_ec) {
                    throw beast::system_error(op_ec);
                }

                beast::error_code shutdown_ec;
                stream.socket().shutdown(tcp::socket::shutdown_both, shutdown_ec);
                stream.socket().close(shutdown_ec);
            }

            const auto& msg = parser.get();
            const int status_code = msg.result_int();

            // Follow HTTP redirects
            if ((status_code == 301 || status_code == 302 || status_code == 303 || status_code == 307
                 || status_code == 308)
                && redirect_count < MAX_REDIRECTS)
            {
                auto loc_it = msg.base().find(http::field::location);
                if (loc_it != msg.base().end() && !loc_it->value().empty()) {
                    current_url = resolve_redirect_url(current_url, std::string(loc_it->value()));
                    continue;
                }
            }

            auto ct_it = msg.base().find(http::field::content_type);
            if (ct_it != msg.base().end()) {
                std::string content_type(ct_it->value());

                // the header can have more than one Content-Type field so we use regex to find any
                static const std::regex json(
                    R"(application/sparql-results\+json|application/json)",
                    std::regex_constants::icase
                );
                static const std::regex xml(
                    R"(application/sparql-results\+xml)",
                    std::regex_constants::icase
                );
                static const std::regex tsv(R"(text/tab-separated-values)", std::regex_constants::icase);
                static const std::regex csv(R"(text/csv)", std::regex_constants::icase);

                // override format with response format, not always is the same as requested
                if (std::regex_search(content_type, tsv)) {
                    format = Format::tsv;
                } else if (std::regex_search(content_type, json)) {
                    format = Format::json;
                } else if (std::regex_search(content_type, xml)) {
                    format = Format::xml;
                } else if (std::regex_search(content_type, csv)) {
                    format = Format::csv;
                }
            }

            response = std::move(parser.get().body());
            return status_code;
        }

        throw std::runtime_error("Too many HTTP redirects");
    } catch (const InterruptedException&) {
        throw;
    } catch (const std::exception& e) {
        throw std::runtime_error("Bad service request to " + current_url.host + ": " + std::string(e.what()));
    }
}
