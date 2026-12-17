#include "response_parser.h"

#include <algorithm>
#include <istream>
#include <streambuf>
#include <string>

#include <boost/property_tree/xml_parser.hpp>

#include "graph_models/rdf_model/conversions.h"
#include "network/sparql/service/request.h"
#include "query/exceptions.h"
#include "query/executor/query_executor/sparql/ttl_writer.h"
#include "query/query_context.h"

using namespace std;

namespace {

constexpr const char* JSON_FORMAT_ERR = "Wrong Content-Type header or response format is inconsistent with "
                                        "W3C JSON specification";

inline bool is_interrupted()
{
    return __atomic_load_n(&get_query_ctx().thread_info.interruption_requested, __ATOMIC_RELAXED);
}

inline void check_interrupted()
{
    if (is_interrupted()) {
        throw InterruptedException();
    }
}

class InterruptibleStringBuf : public std::streambuf {
public:
    explicit InterruptibleStringBuf(const std::string& data) :
        data(data),
        offset(0)
    { }

protected:
    int_type underflow() override
    {
        check_interrupted();
        if (offset >= data.size()) {
            return traits_type::eof();
        }
        constexpr size_t CHUNK_SIZE = 4096;
        const size_t len = std::min(CHUNK_SIZE, data.size() - offset);
        char* begin = const_cast<char*>(data.data() + offset);
        setg(begin, begin, begin + len);
        offset += len;
        return traits_type::to_int_type(*gptr());
    }

private:
    const std::string& data;
    size_t offset;
};

void json_skip_ws(const std::string& s, size_t& pos)
{
    while (pos < s.size()) {
        char c = s[pos];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            ++pos;
        } else {
            break;
        }
    }
}

uint32_t json_parse_hex4(const std::string& s, size_t& pos)
{
    if (pos + 4 > s.size()) {
        throw runtime_error(JSON_FORMAT_ERR);
    }
    uint32_t val = 0;
    for (int i = 0; i < 4; ++i) {
        char c = s[pos++];
        val <<= 4;
        if (c >= '0' && c <= '9') {
            val |= static_cast<uint32_t>(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            val |= static_cast<uint32_t>(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            val |= static_cast<uint32_t>(c - 'A' + 10);
        } else {
            throw runtime_error(JSON_FORMAT_ERR);
        }
    }
    return val;
}

void append_utf8(std::string& out, uint32_t cp)
{
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

void json_parse_string(const std::string& s, size_t& pos, std::string& out)
{
    out.clear();
    if (pos >= s.size() || s[pos] != '"') {
        throw runtime_error(JSON_FORMAT_ERR);
    }
    ++pos;
    while (pos < s.size()) {
        unsigned char uc = static_cast<unsigned char>(s[pos++]);
        if (uc == '"') {
            return;
        }
        if (uc < 0x20) {
            throw runtime_error(JSON_FORMAT_ERR);
        }
        if (uc != '\\') {
            out.push_back(static_cast<char>(uc));
            continue;
        }
        if (pos >= s.size()) {
            throw runtime_error(JSON_FORMAT_ERR);
        }
        char esc = s[pos++];
        switch (esc) {
        case '"':
            out.push_back('"');
            break;
        case '\\':
            out.push_back('\\');
            break;
        case '/':
            out.push_back('/');
            break;
        case 'b':
            out.push_back('\b');
            break;
        case 'f':
            out.push_back('\f');
            break;
        case 'n':
            out.push_back('\n');
            break;
        case 'r':
            out.push_back('\r');
            break;
        case 't':
            out.push_back('\t');
            break;
        case 'u': {
            uint32_t cp = json_parse_hex4(s, pos);
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                if (pos + 2 <= s.size() && s[pos] == '\\' && s[pos + 1] == 'u') {
                    pos += 2;
                    uint32_t low = json_parse_hex4(s, pos);
                    if (low < 0xDC00 || low > 0xDFFF) {
                        throw runtime_error(JSON_FORMAT_ERR);
                    }
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                } else {
                    throw runtime_error(JSON_FORMAT_ERR);
                }
            }
            append_utf8(out, cp);
            break;
        }
        default:
            throw runtime_error(JSON_FORMAT_ERR);
        }
    }
    throw runtime_error(JSON_FORMAT_ERR);
}

void json_skip_value(const std::string& s, size_t& pos, int depth = 0)
{
    if (depth > 256) {
        throw runtime_error(JSON_FORMAT_ERR);
    }
    check_interrupted();
    json_skip_ws(s, pos);
    if (pos >= s.size()) {
        throw runtime_error(JSON_FORMAT_ERR);
    }
    char c = s[pos];
    if (c == '"') {
        std::string ignored;
        json_parse_string(s, pos, ignored);
        return;
    }
    if (c == '{') {
        ++pos;
        json_skip_ws(s, pos);
        if (pos < s.size() && s[pos] == '}') {
            ++pos;
            return;
        }
        std::string key;
        while (true) {
            check_interrupted();
            json_skip_ws(s, pos);
            json_parse_string(s, pos, key);
            json_skip_ws(s, pos);
            if (pos >= s.size() || s[pos] != ':') {
                throw runtime_error(JSON_FORMAT_ERR);
            }
            ++pos;
            json_skip_value(s, pos, depth + 1);
            json_skip_ws(s, pos);
            if (pos >= s.size()) {
                throw runtime_error(JSON_FORMAT_ERR);
            }
            if (s[pos] == ',') {
                ++pos;
            } else if (s[pos] == '}') {
                ++pos;
                return;
            } else {
                throw runtime_error(JSON_FORMAT_ERR);
            }
        }
    }
    if (c == '[') {
        ++pos;
        json_skip_ws(s, pos);
        if (pos < s.size() && s[pos] == ']') {
            ++pos;
            return;
        }
        while (true) {
            check_interrupted();
            json_skip_value(s, pos, depth + 1);
            json_skip_ws(s, pos);
            if (pos >= s.size()) {
                throw runtime_error(JSON_FORMAT_ERR);
            }
            if (s[pos] == ',') {
                ++pos;
            } else if (s[pos] == ']') {
                ++pos;
                return;
            } else {
                throw runtime_error(JSON_FORMAT_ERR);
            }
        }
    }
    if (s.compare(pos, 4, "true") == 0) {
        pos += 4;
        return;
    }
    if (s.compare(pos, 5, "false") == 0) {
        pos += 5;
        return;
    }
    if (s.compare(pos, 4, "null") == 0) {
        pos += 4;
        return;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        if (s[pos] == '-') {
            ++pos;
        }
        if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') {
            throw runtime_error(JSON_FORMAT_ERR);
        }
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
            ++pos;
        }
        if (pos < s.size() && s[pos] == '.') {
            ++pos;
            if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') {
                throw runtime_error(JSON_FORMAT_ERR);
            }
            while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
                ++pos;
            }
        }
        if (pos < s.size() && (s[pos] == 'e' || s[pos] == 'E')) {
            ++pos;
            if (pos < s.size() && (s[pos] == '+' || s[pos] == '-')) {
                ++pos;
            }
            if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') {
                throw runtime_error(JSON_FORMAT_ERR);
            }
            while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
                ++pos;
            }
        }
        return;
    }
    throw runtime_error(JSON_FORMAT_ERR);
}

} // namespace

ResponseParser::ResponseParser(
    std::string&& query,
    std::string&& prefixes,
    std::variant<VarId, std::string> var_or_iri,
    const std::set<VarId>& scope_vars,
    const std::set<VarId>& fixed_vars
) :
    query(query),
    prefixes(prefixes),
    var_or_iri(var_or_iri),
    scope_vars(scope_vars),
    fixed_vars(fixed_vars)
{
    request_duration = chrono::seconds(0);
    parse_duration = chrono::seconds(0);
    format = Format::json; // default response format, consume overrides it with response format
}

// Implements the operator begin method.
// Builds the request parts, send the request and depending on the format it parse the response.
// Any error within this method is thrown.
void ResponseParser::begin(Binding& parent_binding)
{
    this->parent_binding = &parent_binding;
    format = Format::json; // default response format, send_service_request overrides it with response format

    SPARQL::ServiceUrl url;
    string body;
    parse_iri_and_body(url, body); // build the request parts

    int response_status;
    string response;
    auto start_request = chrono::system_clock::now();

    response_status = SPARQL::send_service_request(url, body, response, format);
    request_duration += chrono::system_clock::now() - start_request;
    if (response_status != 200) {
        string detail;
        if (!response.empty()) {
            constexpr size_t MAX_ERR_LEN = 200;
            detail = " - ";
            for (size_t i = 0; i < response.size() && detail.size() < MAX_ERR_LEN + 3; ++i) {
                char c = response[i];
                detail += (c == '\r' || c == '\n') ? ' ' : c;
            }
            if (response.size() > MAX_ERR_LEN) {
                detail += "...";
            }
        }
        throw runtime_error(
            "Bad Request to " + url.host + " with HTTP response status code: " + to_string(response_status)
            + detail
        );
    }
    if (response.empty()) {
        throw runtime_error("Empty response");
    }

    auto start_parse = chrono::system_clock::now();
    switch (format) {
    case Format::json: {
        this->response = std::move(response);
        init_json_bindings();
        break;
    }
    case Format::xml: {
        boost::property_tree::ptree pt;
        InterruptibleStringBuf buf(response);
        std::istream is(&buf);
        try {
            boost::property_tree::read_xml(is, pt); // parse response
            results = std::move(pt.get_child("sparql.results"));
        } catch (const InterruptedException&) {
            throw;
        } catch (exception const&) {
            throw runtime_error(
                "Wrong Content-Type header or response format is inconsistent with W3C XML specification"
            );
        }
        result = results.begin(); // store first result
        break;
    }
    case Format::tsv: {
        this->response = std::move(response); // need to save the response
        if (!header_automata()) {
            throw runtime_error("Wrong TSV response format, the variable name found is not a query variable");
        }
        line_end = this->response.find('\n');
        break;
    }
    case Format::csv: {
        throw runtime_error("CSV Content-Type header is not supported");
    }
    }
    parse_duration += chrono::system_clock::now() - start_parse; // parsing duration is underestimated
}

// Implements the operator next method.
// Returns true if there was a next binding and false otherwise.
// Try to extract the binding from the response structure. Throws an error if fails.
bool ResponseParser::next()
{
    for (auto var_id : scope_vars) {
        if (fixed_vars.find(var_id) == fixed_vars.end()) {
            parent_binding->add(var_id, ObjectId::get_null());
        }
    }
    switch (format) {
    case Format::json: {
        return extract_object_json();
    }
    case Format::xml: {
        return extract_object_xml();
    }
    case Format::tsv: {
        return response_automata(); // line_end gets updated with next result
    }
    case Format::csv: {
        throw runtime_error("CSV Content-Type header is not supported");
    }
    }
    return false;
}

// Implements the operator reset method.
// The formats which implement the same logic are grouped.
// Does not consume the API again.
void ResponseParser::reset()
{
    switch (format) {
    case Format::json: {
        json_pos = json_bindings_start;
        json_first_binding = true;
        json_done = false;
        break;
    }
    case Format::xml: {
        result = results.begin();
        break;
    }
    case Format::tsv: {
        line_end = response.find('\n');
        break;
    }
    case Format::csv: {
        throw runtime_error("CSV Content-Type header is not supported");
    }
    }
}

// Method to build the parts of the request that is going to be sent.
// The only schemes allowed are http and https.
void ResponseParser::parse_iri_and_body(SPARQL::ServiceUrl& url, string& body)
{
    if (std::holds_alternative<std::string>(var_or_iri)) {
        current_iri = std::get<std::string>(var_or_iri);
    } else {
        auto oid = (*parent_binding)[std::get<VarId>(var_or_iri)];
        if (RDF_OID::get_generic_type(oid) != RDF_OID::GenericType::IRI) {
            throw runtime_error("SERVICE VAR is not a SPARQL endpoint");
        }

        current_iri = SPARQL::Conversions::unpack_iri(oid);
    }

    if (bnode_maps.find(current_iri) == bnode_maps.end()) {
        bnode_maps.insert({ current_iri, unordered_map<string, uint64_t>() });
    }

    url = SPARQL::parse_service_url(current_iri);

    string values_header =
        "VALUES ("; // If query has a VALUES for a join var, 2 VALUES means the intersection (the expected result)
    stringstream values_body;
    values_body << "{(";
    bool has_bound_values = false;
    for (auto var_id : fixed_vars) {
        auto oid = (*parent_binding)[var_id];
        if (!oid.is_null()) {
            has_bound_values = true;
            auto var_name = get_query_ctx().get_var_name(var_id);
            values_header += " ?" + var_name;

            values_body << " ";
            write_and_escape_ttl(values_body, oid);
        }
    }

    if (has_bound_values && !query.empty() && query.back() == '}') {
        values_header += " ) ";
        values_body << " )}\n";
        body = prefixes + "SELECT * WHERE " + query.substr(0, query.size() - 1) + values_header
             + values_body.str() + '}';
    } else {
        body = prefixes + "SELECT * WHERE " + query;
    }
}

// Method to extract the next binding from a property tree built from JSON.
// Locate the start of "results.bindings" array in a W3C SPARQL JSON response without building a DOM.
void ResponseParser::init_json_bindings()
{
    json_pos = 0;
    json_bindings_start = 0;
    json_first_binding = true;
    json_done = false;

    // Skip optional UTF-8 BOM
    if (response.size() >= 3 && static_cast<unsigned char>(response[0]) == 0xEF
        && static_cast<unsigned char>(response[1]) == 0xBB && static_cast<unsigned char>(response[2]) == 0xBF)
    {
        json_pos = 3;
    }

    json_skip_ws(response, json_pos);
    if (json_pos >= response.size() || response[json_pos] != '{') {
        throw runtime_error(JSON_FORMAT_ERR);
    }
    ++json_pos;

    json_skip_ws(response, json_pos);
    if (json_pos < response.size() && response[json_pos] == '}') {
        throw runtime_error(JSON_FORMAT_ERR);
    }

    string key;
    while (true) {
        check_interrupted();
        json_skip_ws(response, json_pos);
        json_parse_string(response, json_pos, key);
        json_skip_ws(response, json_pos);
        if (json_pos >= response.size() || response[json_pos] != ':') {
            throw runtime_error(JSON_FORMAT_ERR);
        }
        ++json_pos;

        if (key == "results") {
            json_skip_ws(response, json_pos);
            if (json_pos >= response.size() || response[json_pos] != '{') {
                throw runtime_error(JSON_FORMAT_ERR);
            }
            ++json_pos;
            json_skip_ws(response, json_pos);
            if (json_pos < response.size() && response[json_pos] == '}') {
                throw runtime_error(JSON_FORMAT_ERR);
            }

            string inner_key;
            while (true) {
                check_interrupted();
                json_skip_ws(response, json_pos);
                json_parse_string(response, json_pos, inner_key);
                json_skip_ws(response, json_pos);
                if (json_pos >= response.size() || response[json_pos] != ':') {
                    throw runtime_error(JSON_FORMAT_ERR);
                }
                ++json_pos;

                if (inner_key == "bindings") {
                    json_skip_ws(response, json_pos);
                    if (json_pos >= response.size() || response[json_pos] != '[') {
                        throw runtime_error(JSON_FORMAT_ERR);
                    }
                    ++json_pos;
                    json_bindings_start = json_pos;
                    return;
                }

                json_skip_value(response, json_pos);
                json_skip_ws(response, json_pos);
                if (json_pos >= response.size()) {
                    throw runtime_error(JSON_FORMAT_ERR);
                }
                if (response[json_pos] == ',') {
                    ++json_pos;
                } else {
                    throw runtime_error(JSON_FORMAT_ERR);
                }
            }
        }

        json_skip_value(response, json_pos);
        json_skip_ws(response, json_pos);
        if (json_pos >= response.size()) {
            throw runtime_error(JSON_FORMAT_ERR);
        }
        if (response[json_pos] == ',') {
            ++json_pos;
        } else {
            throw runtime_error(JSON_FORMAT_ERR);
        }
    }
}

// Incrementally extract the next binding directly from the JSON response buffer.
// Returns true if there was a next binding and false otherwise.
// The method will throw an error if the response structure does not follow the W3C JSON specification.
bool ResponseParser::extract_object_json()
{
    if (json_done) {
        return false;
    }

    check_interrupted();
    json_skip_ws(response, json_pos);
    if (json_pos >= response.size()) {
        throw runtime_error(JSON_FORMAT_ERR);
    }
    if (response[json_pos] == ']') {
        ++json_pos;
        json_done = true;
        return false;
    }

    if (!json_first_binding) {
        if (response[json_pos] != ',') {
            throw runtime_error(JSON_FORMAT_ERR);
        }
        ++json_pos;
        json_skip_ws(response, json_pos);
    }

    if (json_pos >= response.size() || response[json_pos] != '{') {
        throw runtime_error(JSON_FORMAT_ERR);
    }
    ++json_pos;
    json_first_binding = false;

    json_skip_ws(response, json_pos);
    if (json_pos < response.size() && response[json_pos] == '}') {
        ++json_pos;
        return true;
    }

    string var_name;
    string field_key;
    string attr_type;
    string attr_value;
    string attr_lang;
    string attr_datatype;

    while (true) {
        check_interrupted();
        json_skip_ws(response, json_pos);
        json_parse_string(response, json_pos, var_name);
        json_skip_ws(response, json_pos);
        if (json_pos >= response.size() || response[json_pos] != ':') {
            throw runtime_error(JSON_FORMAT_ERR);
        }
        ++json_pos;

        bool found = false;
        auto var_id = get_query_ctx().get_var(var_name, &found);
        if (!found || scope_vars.find(var_id) == scope_vars.end()) {
            json_skip_value(response, json_pos);
        } else {
            json_skip_ws(response, json_pos);
            if (json_pos >= response.size() || response[json_pos] != '{') {
                throw runtime_error(JSON_FORMAT_ERR);
            }
            ++json_pos;

            bool has_type = false;
            bool has_value = false;
            bool has_lang = false;
            bool has_datatype = false;
            attr_type.clear();
            attr_value.clear();
            attr_lang.clear();
            attr_datatype.clear();

            json_skip_ws(response, json_pos);
            if (json_pos >= response.size() || response[json_pos] == '}') {
                throw runtime_error(JSON_FORMAT_ERR);
            }

            while (true) {
                json_skip_ws(response, json_pos);
                json_parse_string(response, json_pos, field_key);
                json_skip_ws(response, json_pos);
                if (json_pos >= response.size() || response[json_pos] != ':') {
                    throw runtime_error(JSON_FORMAT_ERR);
                }
                ++json_pos;
                json_skip_ws(response, json_pos);

                if (field_key == "type") {
                    json_parse_string(response, json_pos, attr_type);
                    has_type = true;
                } else if (field_key == "value") {
                    json_parse_string(response, json_pos, attr_value);
                    has_value = true;
                } else if (field_key == "xml:lang") {
                    json_parse_string(response, json_pos, attr_lang);
                    has_lang = true;
                } else if (field_key == "datatype") {
                    json_parse_string(response, json_pos, attr_datatype);
                    has_datatype = true;
                } else {
                    json_skip_value(response, json_pos);
                }

                json_skip_ws(response, json_pos);
                if (json_pos >= response.size()) {
                    throw runtime_error(JSON_FORMAT_ERR);
                }
                if (response[json_pos] == ',') {
                    ++json_pos;
                } else if (response[json_pos] == '}') {
                    ++json_pos;
                    break;
                } else {
                    throw runtime_error(JSON_FORMAT_ERR);
                }
            }

            if (!has_type || !has_value) {
                throw runtime_error(JSON_FORMAT_ERR);
            }

            string extra_data;
            if (attr_type == "literal" || attr_type == "typed-literal") {
                if (has_lang) { // check xml:lang first (RDF 1.1 also sends rdf:langString datatype)
                    extra_data = attr_lang;
                    attr_type = "lang";
                } else if (has_datatype) {
                    extra_data = attr_datatype;
                    attr_type = "datatype";
                } else {
                    attr_type = "literal";
                }
            }

            ObjectId object_id = get_object_id(attr_type, attr_value, extra_data);
            parent_binding->add(var_id, object_id);
        }

        json_skip_ws(response, json_pos);
        if (json_pos >= response.size()) {
            throw runtime_error(JSON_FORMAT_ERR);
        }
        if (response[json_pos] == ',') {
            ++json_pos;
        } else if (response[json_pos] == '}') {
            ++json_pos;
            return true;
        } else {
            throw runtime_error(JSON_FORMAT_ERR);
        }
    }
}

// Method to extract the next binding from a property tree built from XML.
// Returns true if there was a next binding and false otherwise.
// The method will throw an error if the response structure does not follow the W3 XML specification.
bool ResponseParser::extract_object_xml()
{
    if (result == results.end())
        return false;
    if (result->first == "<xmlattr>")
        ++result; // sometimes results XML variable has a XML attribute
    if (result == results.end())
        return false;

    for (auto& attr : result->second.get_child("")) {
        if (attr.first == "<xmlattr>")
            continue;
        // process variable info and its specific type
        string attr_name = attr.second.get<string>("<xmlattr>.name");
        bool found;
        auto var_id = get_query_ctx().get_var(attr_name, &found);
        if (found && scope_vars.find(var_id) != scope_vars.end()) {
            string attr_type, attr_value, extra_data = "";
            if (attr.second.count("literal")) { // checks if there is a literal child before extracting it
                attr_type = "literal";
                auto var = attr.second.get_child("literal");
                if (var.count("<xmlattr>") && var.get_child("<xmlattr>").count("xml:lang")) {
                    extra_data = var.get<string>("<xmlattr>.xml:lang");
                    attr_type = "lang";
                } else if (var.count("<xmlattr>") && var.get_child("<xmlattr>").count("datatype")) {
                    extra_data = var.get<string>("<xmlattr>.datatype");
                    attr_type = "datatype";
                }
                attr_value = var.get<string>("");
            } else if (attr.second.count("uri")) { // checks if there is an uri child before extracting it
                attr_type = "uri";
                attr_value = attr.second.get<string>("uri");
            } else if (
                attr.second.count("bnode")
            ) { // checks if there is a blank node child before extracting it
                attr_type = "bnode";
                attr_value = attr.second.get<string>("bnode");
            }
            // set ObjectId in respective var of binding
            ObjectId object_id;
            object_id = get_object_id(attr_type, attr_value, extra_data);
            parent_binding->add(var_id, object_id); // update parent binding
        }
    }
    ++result;
    return true;
}

// Method to automata parse the header of a TSV.
// Returns the status of the parsing (true is ended successfully).
// After calling this method the ResponseParser header variable is ready to use.
// Valid TSV header: '?var1\t?var2'.
bool ResponseParser::header_automata()
{
    header.clear();
    auto pos = response.find('\n'); // pos is also the size we want to read
    if (pos == string::npos)
        pos = response.length(); // response is not empty
    if (pos == 0)
        return false;
    if (response[pos - 1] == '\r')
        pos -= 1;
    if (pos == 0)
        return false;

    string header_token;
    for (char c : response.substr(0, pos)) {
        if (c == '\t') {
            bool found;
            auto var_id = get_query_ctx().get_var(header_token, &found);
            if (found && scope_vars.find(var_id) != scope_vars.end()) {
                header.push_back(header_token); // store header variable names
            } else {
                return false;
            }
            header_token.clear();
        } else if (c != '?' && c != '\"') { // (c != '\"') shouldn't be necessary, gives some more robustness
            header_token += c;
        }
    }
    bool found;
    auto var_id = get_query_ctx().get_var(header_token, &found);
    if (found && scope_vars.find(var_id) != scope_vars.end()) {
        header.push_back(header_token); // store header variable names
    } else {
        return false;
    }
    return true;
}

// Method to automata parse the response for TSV.
// Returns true if there was a next binding and false otherwise.
// The quotes escaped within strings are skipped.
// If parser finds '\\' + 't' writes '\t' in the string (t|b|f|n).
bool ResponseParser::response_automata()
{
    if (line_end >= response.length() - 1)
        return false;

    // States
    bool in_simple_string = false, in_double_string = false;
    bool in_datatype = false, in_lang = false;
    bool in_integer = false, in_decimal = false;
    bool in_bnode = false;
    bool in_uri = false;
    bool escaped = false;
    bool first_char = true;
    string attr_value, attr_type, extra_data;
    size_t header_index = 0;
    char c;
    size_t pos;

    for (pos = line_end + 1; pos < response.length(); pos++) {
        if ((pos & 0xFFF) == 0) {
            check_interrupted();
        }
        c = response.at(pos);

        // Token parsing finished
        if (c == '\t' || c == '\n' || (pos == response.length() - 1)) {
            // not \n because that can be the last char
            if (c != '\n' && (pos == response.length() - 1) && (in_datatype || in_lang))
                extra_data += c;
            if (c != '\n' && (pos == response.length() - 1))
                attr_value += c;

            if (header_index >= header.size()) {
                throw runtime_error("Response format is inconsistent with W3C CSV/TSV specification");
            }

            ObjectId object_id;
            if (attr_value.empty()) {
                object_id = ObjectId::get_null();
            } else {
                if (in_bnode) {
                    in_bnode = false;
                    attr_type = "bnode";

                } else if (in_uri) {
                    in_uri = false;
                    attr_type = "uri";
                    attr_value.pop_back(); // erase '>' in uri

                } else if (in_double_string || in_simple_string) {
                    in_double_string = false;
                    in_simple_string = false;
                    attr_type = "literal";
                    attr_value.pop_back(); // erase '\'' or '\"' in literal

                } else if (in_lang) {
                    in_lang = false;
                    attr_type = "lang";

                } else if (in_datatype) {
                    in_datatype = false;
                    attr_type = "datatype";
                    extra_data.pop_back(); // erase '>' in datatype

                } else if (in_integer) {
                    in_integer = false;
                    attr_type = "datatype";
                    extra_data = "http://www.w3.org/2001/XMLSchema#integer";

                } else if (in_decimal) {
                    in_decimal = false;
                    attr_type = "datatype";
                    extra_data = "http://www.w3.org/2001/XMLSchema#decimal";

                } else {
                    attr_type = "literal";
                }

                object_id = get_object_id(attr_type, attr_value, extra_data);
            }
            bool found;
            auto var_id = get_query_ctx().get_var(header[header_index], &found);
            if (found && scope_vars.find(var_id) != scope_vars.end()) {
                parent_binding->add(var_id, object_id); // update parent binding
            }
            attr_value.clear();
            extra_data.clear();
            first_char = true;
            ++header_index;
            if (c == '\n' || (pos == response.length() - 1)) { // binding parsing is finished
                if (header_index != header.size()) {
                    throw runtime_error("Response format is inconsistent with W3C CSV/TSV specification");
                }
                line_end = pos;
                return true;
            }

            // Process the first char and set the variable type
        } else if (first_char) {
            switch (c) {
            case '<': {
                in_uri = true;
                break;
            }
            case '\"': {
                in_double_string = true;
                break;
            }
            case '\'': {
                in_simple_string = true;
                break;
            }
            case '_': {
                if ((pos <= response.length() - 2) && (response.at(pos + 1) == ':')) { // 1-lookahead
                    in_bnode = true;
                    ++pos;
                } else {
                    attr_value += c;
                }
                break;
            }
            default: {
                in_integer = true;
                if (c != '\r')
                    attr_value += c;
                break;
            }
            }
            first_char = false;

            // Process the next char of a escape
        } else if (escaped) { // assumes that languages and datatypes does not have escaped chars
            escaped = false;
            switch (c) {
            case 't': {
                attr_value += '\t';
                break;
            }
            case 'b': {
                attr_value += '\b';
                break;
            }
            case 'n': {
                attr_value += '\n';
                break;
            }
            case 'r': {
                attr_value += '\r';
                break;
            }
            case 'f': {
                attr_value += '\f';
                break;
            }
            case '\"': {
                attr_value += '\"';
                break;
            }
            case '\'': {
                attr_value += '\'';
                break;
            }
            case '\\': {
                attr_value += '\\';
                break;
            }
            default: {
                attr_value += '\\';
                attr_value += c;
                break;
            }
            }

            // Build extra data
        } else if (in_lang || in_datatype) {
            extra_data += c;

            // Check if literal is a datatype variable, the quotation marks are not escaped
        } else if (
            ((in_simple_string && c == '\'') || (in_double_string && c == '\"'))
            && (pos <= response.length() - 4) && (response.compare(pos + 1, 3, "^^<") == 0)
        ) { // 3-lookahead
            in_simple_string = false;
            in_double_string = false;
            in_datatype = true;
            pos += 3;

            // Check if literal is a language variable, the quotation marks are not escaped
        } else if (
            ((in_simple_string && c == '\'') || (in_double_string && c == '\"'))
            && (pos <= response.length() - 2) && (response.at(pos + 1) == '@')
        ) { // 1-lookahead
            in_simple_string = false;
            in_double_string = false;
            in_lang = true;
            pos += 1;

        } else if (c == '\\') {
            escaped = true;

        } else if (in_integer && (c == ',' || c == '.')) {
            in_integer = false;
            in_decimal = true;
            attr_value += c;

        } else {
            attr_value += c;
        }
    }
    line_end = pos; // this line should not execute, just a security measure
    return true; // avoid warning
}

ObjectId get_ill_typed(const string& str, const string& datatype)
{
    return SPARQL::Conversions::pack_string_datatype(datatype, str);
}

// Method to get an ObjectId given the type of the attribute.
// Returns the built ObjectId.
// All variable types from the specification can be built.
ObjectId
    ResponseParser::get_object_id(const string& attr_type, const string& attr_value, const string& extra_data)
{
    string new_type = "";
    if (attr_type == "datatype") {
        return SPARQL::Conversions::try_pack_string_datatype(extra_data, attr_value);
    }

    if (attr_type == "uri") {
        return SPARQL::Conversions::pack_iri(attr_value);
    } else if (new_type == "literal" || attr_type == "literal") {
        return SPARQL::Conversions::pack_string_simple(attr_value);
    } else if (attr_type == "lang") {
        return SPARQL::Conversions::pack_string_lang(extra_data, attr_value);
    } else if (attr_type == "bnode") {
        uint64_t bnode_id = get_bnode_id(attr_value);
        return SPARQL::Conversions::pack_blank_tmp(bnode_id);
    } else {
        return ObjectId::get_null();
    }
}

// Method to get the ID for a given blank node.
// Returns the blank node ID.
// The bnode ID series starts after the series in the catalog and the scope its just within the service response.
uint64_t ResponseParser::get_bnode_id(const string& value)
{
    auto it = bnode_maps[current_iri].find(value);
    if (it == bnode_maps[current_iri].end()) {
        auto res = get_query_ctx().get_new_blank_node();
        bnode_maps[current_iri].insert({ value, res });
        return res;
    } else {
        return it->second;
    }
}
