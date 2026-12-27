#include "http/HttpRequestParser.hpp"
#include "http/HttpSyntax.hpp"

#include <cctype>
#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

/*
 Part 2: the body.
 A body is read by COUNTING bytes: never look for "\r\n" inside it.
   - decideBody(): is there a body, and how does it end?
   - Content-Length: parseBody()
   - chunked:        parseChunkSize / parseChunkData / parseChunkCrlf / parseChunkTrailers
*/

/*
 Called at the empty line that ends the headers (after the Host check).
*/
bool HttpRequestParser::decideBody()
{
    const bool hasTE = _request.hasHeader("Transfer-Encoding");
    const bool hasCL = _request.hasHeader("Content-Length");

    if (hasTE && hasCL)
        return fail(400, "Content-Length with Transfer-Encoding");

    if (hasTE)
    {
        if (!HttpSyntax::equalsNoCase(HttpSyntax::trim(_request.header("Transfer-Encoding")), "chunked"))
            return fail(501, "unsupported Transfer-Encoding");
        _state = State::ChunkSize;
        return true;
    }

    if (hasCL)
    {
        // contentLength() returns nothing for "abc", "-1", "+5", overflow...
        const std::optional<std::size_t> length = _request.contentLength();
        if (!length)
            return fail(400, "invalid Content-Length");
        if (*length > _maxBody)
            return fail(413, "body too large");
        if (*length == 0)
        {
            _state = State::Done;
            return true;
        }
        _bodyExpected = *length;
        _state = State::Body;
        return true;
    }

    _state = State::Done;                       // no body
    return true;
}

/*
 Content-Length: exactly N bytes.
*/
bool HttpRequestParser::parseBody()
{
    if (_buffer.size() < _bodyExpected)
        return false;                           // wait for more bytes

    _request.body.assign(_buffer, 0, _bodyExpected);
    _buffer.erase(0, _bodyExpected);            // the rest = next request
    _state = State::Done;
    return true;
}

/*
 Chunked: "<hex size>[;ext]\r\n<data>\r\n" ... "0\r\n" [trailers] "\r\n"
*/
bool HttpRequestParser::parseChunkSize()
{
    std::string line;
    if (!takeLine(line, kMaxHeaderLine, 400))
        return false;

    const std::string_view hex = HttpSyntax::trim(std::string_view(line).substr(0, line.find(';')));
    if (hex.empty())
        return fail(400, "empty chunk size");

    std::size_t size = 0;
    for (char c : hex)
    {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (!std::isxdigit(uc))
            return fail(400, "invalid chunk size");
        if (size > (std::numeric_limits<std::size_t>::max() >> 4))
            return fail(400, "chunk size overflow");
        size = size * 16 + static_cast<std::size_t>(HttpSyntax::hexValue(uc));
    }

    if (size > _maxBody - _request.body.size())
        return fail(413, "body too large");

    if (size == 0)
    {
        _state = State::ChunkTrailers;
        return true;
    }
    _chunkRemaining = size;
    _state = State::ChunkData;
    return true;
}

bool HttpRequestParser::parseChunkData()
{
    if (_buffer.empty())
        return false;

    // take what is here now, up to the end of the chunk
    const std::size_t n = (_buffer.size() < _chunkRemaining) ? _buffer.size() : _chunkRemaining;
    _request.body.append(_buffer, 0, n);
    _buffer.erase(0, n);
    _chunkRemaining -= n;

    if (_chunkRemaining == 0)
        _state = State::ChunkCrlf;
    return true;
}

bool HttpRequestParser::parseChunkCrlf()
{
    if (_buffer.size() < 2)
    {
        if (!_buffer.empty() && _buffer[0] != '\r')
            return fail(400, "missing CRLF after chunk data");
        return false;
    }
    if (_buffer.compare(0, 2, "\r\n") != 0)
        return fail(400, "missing CRLF after chunk data");

    _buffer.erase(0, 2);
    _state = State::ChunkSize;
    return true;
}

bool HttpRequestParser::parseChunkTrailers()
{
    std::string line;
    if (!takeLine(line, kMaxHeaderLine, 431))
        return false;

    if (line.empty())
    {
        // the body is complete: describe it as a normal body
        _request.headers.erase("Transfer-Encoding");
        _request.headers["Content-Length"] = std::to_string(_request.body.size());
        _state = State::Done;
        return true;
    }

    // trailer lines are counted but ignored
    _headerBytes += line.size() + 2;
    ++_headerCount;
    if (_headerBytes > kMaxHeaderBytes || _headerCount > kMaxHeaderCount)
        return fail(431, "trailers too large");
    return true;
}
