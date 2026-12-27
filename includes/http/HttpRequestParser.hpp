#ifndef HTTPREQUESTPARSER_HPP
#define HTTPREQUESTPARSER_HPP

#include <cstddef>
#include <string>
#include <string_view>

#include "HttpRequest.hpp"
#include "ParseResult.hpp"

/*
 Which part of the request the parser is reading.
 The connection uses it to choose ReadingHeaders / ReadingBody.
*/
enum class ParsePhase {
    RequestLineAndHeaders,
    Body
};

/*
 Turns bytes from one connection into HttpRequest objects.

 How the caller uses it:
   ParseResult r = parser.feed(newBytes);
   - INCOMPLETE: wait for more bytes and call feed() again;
   - COMPLETE:   req = parser.takeRequest(); the bytes after
                 r.bytesConsumed belong to the next request: feed them later;
   - ERROR:      answer with r.httpStatus and close the connection.

 Every byte must be fed exactly once.
 One parser per connection: it keeps its state between feed() calls.
*/
class HttpRequestParser {
  public:
    // limits: what is bigger than this is rejected
    static constexpr std::size_t kMaxRequestLine = 8192;              // 414
    static constexpr std::size_t kMaxHeaderLine  = 8192;              // 431
    static constexpr std::size_t kMaxHeaderBytes = 32768;             // 431
    static constexpr std::size_t kMaxHeaderCount = 100;               // 431
    static constexpr std::size_t kDefaultMaxBody = 100 * 1024 * 1024; // 413

    HttpRequestParser();

    ParseResult feed(std::string_view bytes);
    HttpRequest takeRequest(); // valid after feed() returns COMPLETE
    void        reset();

    ParsePhase  phase() const noexcept;
    void        setMaxBodySize(std::size_t limit) noexcept; // optional: per server

  private:
    enum class State {
        RequestLine,
        Headers,
        Body,
        ChunkSize,
        ChunkData,
        ChunkCrlf,
        ChunkTrailers,
        Done,
        Failed
    };

    // one step of the state machine:
    //   true  -> progress was made, run the loop again
    //   false -> more bytes are needed, or fail() was called
    bool parseRequestLine();
    bool parseHeaders();
    bool parseBody();
    bool parseChunkSize();
    bool parseChunkData();
    bool parseChunkCrlf();
    bool parseChunkTrailers();

    bool takeLine(std::string& line, std::size_t limit, int tooLongStatus);
    bool addHeader(std::string name, std::string value);
    bool decideBody();
    bool fail(int code, std::string why);

    State       _state;
    std::string _buffer;         // received bytes not used yet
    HttpRequest _request;        // the request being filled

    std::size_t _headerBytes;    // size of all header lines so far
    std::size_t _headerCount;    // number of header lines so far
    std::size_t _bodyExpected;   // Content-Length
    std::size_t _chunkRemaining; // bytes left in the current chunk
    std::size_t _maxBody;        // body limit (413)

    int         _error;          // HTTP status when _state == Failed
    std::string _diagnostic;     // reason, for logs
};

#endif