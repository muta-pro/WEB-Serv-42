#include "http/HttpRequestParser.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

/*
 The engine of the parser: the public API (what the network layer uses),
 the state loop, and the small tools shared by every step.

 Part 1 (request line + headers): HttpRequestParserHead.cpp
 Part 2 (body):                   HttpRequestParserBody.cpp

 RULE for every parse step (parseRequestLine, parseHeaders, ...):
   - erase from _buffer every byte it has used;
   - return true  -> progress was made, the loop runs again;
   - return false -> more bytes are needed, or fail() was called.
*/

/* ===================== public ===================== */

HttpRequestParser::HttpRequestParser()
    : _maxBody(kDefaultMaxBody)
{
    reset();
}

ParseResult HttpRequestParser::feed(std::string_view bytes)
{
    ParseResult result;

    // 0. already finished: the caller must call takeRequest() or reset() first
    if (_state == State::Done || _state == State::Failed)
    {
        result.status = (_state == State::Done) ? ParseStatus::COMPLETE
                                                : ParseStatus::ERROR;
        result.httpStatus = _error;
        result.diagnostic = _diagnostic;
        return result;                          // bytesConsumed = 0
    }

    // 1. keep the new piece (copy: the view points to the caller's memory)
    _buffer.append(bytes.data(), bytes.size());

    // 2. read as much as possible
    bool progress = true;
    while (progress && _state != State::Done && _state != State::Failed)
    {
        switch (_state)
        {
            case State::RequestLine:   progress = parseRequestLine();   break;
            case State::Headers:       progress = parseHeaders();       break;
            case State::Body:          progress = parseBody();          break;
            case State::ChunkSize:     progress = parseChunkSize();     break;
            case State::ChunkData:     progress = parseChunkData();     break;
            case State::ChunkCrlf:     progress = parseChunkCrlf();     break;
            case State::ChunkTrailers: progress = parseChunkTrailers(); break;
            default:                   progress = false;                break;
        }
    }

    // 3. say what happened
    result.bytesConsumed = bytes.size();        // INCOMPLETE / ERROR: everything taken

    if (_state == State::Done)
    {
        // what is still in _buffer is the start of the NEXT request:
        // give it back to the caller (it will be fed again later)
        result.status = ParseStatus::COMPLETE;
        const std::size_t leftover = _buffer.size();
        result.bytesConsumed = (leftover <= bytes.size()) ? bytes.size() - leftover : 0;
        _buffer.clear();
    }
    else if (_state == State::Failed)
    {
        result.status = ParseStatus::ERROR;
        result.httpStatus = _error;
        result.diagnostic = _diagnostic;
    }
    return result;
}

HttpRequest HttpRequestParser::takeRequest()
{
    HttpRequest request = std::move(_request);  // move: no copy of a big body
    reset();                                    // ready for the next request
    return request;
}

void HttpRequestParser::reset()
{
    _state = State::RequestLine;
    _buffer.clear();
    _request = HttpRequest();
    _headerBytes = 0;
    _headerCount = 0;
    _bodyExpected = 0;
    _chunkRemaining = 0;
    _error = 0;
    _diagnostic.clear();
    // _maxBody is kept: it is a setting, not part of one request
}

ParsePhase HttpRequestParser::phase() const noexcept
{
    if (_state == State::RequestLine || _state == State::Headers)
        return ParsePhase::RequestLineAndHeaders;
    return ParsePhase::Body;
}

void HttpRequestParser::setMaxBodySize(std::size_t limit) noexcept
{
    _maxBody = limit;
}

/* ===================== private: shared tools ===================== */

bool HttpRequestParser::fail(int code, std::string why)
{
    _state = State::Failed;
    _error = code;
    _diagnostic = std::move(why);
    return false;                               // false = stop the loop
}

/*
 Takes the first line out of _buffer, without its "\r\n" (or "\n").
   true  -> `line` is filled and erased from _buffer
   false -> no full line yet, or the line is too long (then fail() was called)
*/
bool HttpRequestParser::takeLine(std::string& line, std::size_t limit, int tooLongStatus)
{
    const std::size_t nl = _buffer.find('\n');
    if (nl == std::string::npos)
    {
        if (_buffer.size() > limit)             // never let the buffer grow forever
            return fail(tooLongStatus, "line too long");
        return false;                           // wait for more bytes
    }

    std::size_t end = nl;
    if (end > 0 && _buffer[end - 1] == '\r')    // accept "\r\n" and "\n"
        --end;
    if (end > limit)
        return fail(tooLongStatus, "line too long");

    line.assign(_buffer, 0, end);
    _buffer.erase(0, nl + 1);
    return true;
}
