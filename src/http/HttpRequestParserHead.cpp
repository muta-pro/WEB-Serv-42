#include "http/HttpRequestParser.hpp"
#include "http/HttpSyntax.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

/*
 Part 1: the request line and the headers.
 Everything here is read LINE by LINE (takeLine), until the empty line.
 At the empty line: the Host check, then decideBody() (part 2) chooses what comes next.
*/

/*
 "METHOD SP target SP HTTP/x.y"
   e.g. "GET /products/list?page=2 HTTP/1.1"
*/
bool HttpRequestParser::parseRequestLine()
{
    std::string line;
    if (!takeLine(line, kMaxRequestLine, 414))
        return false;

    // empty lines before the request are ignored (RFC 9112 2.2)
    if (line.empty())
        return true;

    // cut it in 3 parts at the 2 spaces
    const std::size_t sp1 = line.find(' ');
    const std::size_t sp2 = (sp1 == std::string::npos)
                          ? std::string::npos : line.find(' ', sp1 + 1);
    if (sp2 == std::string::npos || line.find(' ', sp2 + 1) != std::string::npos)
        return fail(400, "request line must have exactly 3 parts");

    const std::string_view view(line);
    const std::string_view method  = view.substr(0, sp1);
    const std::string_view target  = view.substr(sp1 + 1, sp2 - sp1 - 1);
    const std::string_view version = view.substr(sp2 + 1);

    // the method is kept as text: the router decides 405 / 501
    if (!HttpSyntax::isToken(method))
        return fail(400, "invalid method");
    if (!HttpSyntax::isValidTarget(target))
        return fail(400, "invalid target");
    if (!HttpSyntax::looksLikeHttpVersion(version))
        return fail(400, "invalid HTTP version");
    if (version != "HTTP/1.1" && version != "HTTP/1.0")
        return fail(505, "HTTP version not supported");

    _request.method  = std::string(method);
    _request.target  = std::string(target);
    _request.version = std::string(version);

    // path / query: copied as received (no %XX decoding, no ".." handling)
    const std::size_t q = target.find('?');
    _request.path = std::string(target.substr(0, q));
    if (q != std::string_view::npos)
        _request.query = std::string(target.substr(q + 1));

    _state = State::Headers;
    return true;
}

/*
 "Name: value", one per line, until an empty line
*/
bool HttpRequestParser::parseHeaders()
{
    std::string line;
    if (!takeLine(line, kMaxHeaderLine, 431))
        return false;

    if (line.empty())                           // end of the headers
    {
        if (_request.version == "HTTP/1.1" && !_request.hasHeader("Host"))
            return fail(400, "missing Host");
        return decideBody();                    // part 2: is there a body?
    }

    _headerBytes += line.size() + 2;
    ++_headerCount;
    if (_headerBytes > kMaxHeaderBytes || _headerCount > kMaxHeaderCount)
        return fail(431, "headers too large");

    if (line[0] == ' ' || line[0] == '\t')
        return fail(400, "obsolete line folding");

    const std::size_t colon = line.find(':');
    if (colon == std::string::npos)
        return fail(400, "header line without ':'");

    const std::string_view view(line);
    const std::string_view name  = view.substr(0, colon);
    const std::string_view value = HttpSyntax::trim(view.substr(colon + 1));

    if (!HttpSyntax::isToken(name))             // also catches "Host : x"
        return fail(400, "invalid header name");
    if (!HttpSyntax::isValidHeaderValue(value))
        return fail(400, "invalid header value");

    return addHeader(std::string(name), std::string(value));
}

/*
 Duplicate policy: never overwrite a value without deciding.
*/
bool HttpRequestParser::addHeader(std::string name, std::string value)
{
    HeaderMap::iterator found = _request.headers.find(name);
    if (found == _request.headers.end())
    {
        _request.headers.emplace(std::move(name), std::move(value));
        return true;
    }
    if (HttpSyntax::equalsNoCase(name, "Host"))
        return fail(400, "duplicate Host");
    if (HttpSyntax::equalsNoCase(name, "Content-Length"))
    {
        if (found->second != value)
            return fail(400, "conflicting Content-Length");
        return true;                            // same value twice: harmless
    }
    if (HttpSyntax::equalsNoCase(name, "Transfer-Encoding"))
        return fail(400, "duplicate Transfer-Encoding");

    found->second += ", ";                      // other headers: combine
    found->second += value;
    return true;
}
