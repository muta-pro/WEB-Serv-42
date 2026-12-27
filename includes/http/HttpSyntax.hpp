#ifndef HTTPSYNTAX_HPP
#define HTTPSYNTAX_HPP

#include <string_view>

/*
 Small checks of the HTTP grammar (RFC 9110 / 9112).
 No state, no class: each function only looks at the text it receives.
 Used by the request parser (and later by the router).
*/
namespace HttpSyntax {

    // method or header name: letters, digits and !#$%&'*+-.^_`|~
    bool isToken(std::string_view s);

    // "/path?query": starts with '/', no space, no control char, no '#', ASCII only
    bool isValidTarget(std::string_view s);

    // "HTTP/x.y" with x and y digits (supported or not)
    bool looksLikeHttpVersion(std::string_view v);

    // header value: visible chars and tab, no other control char
    bool isValidHeaderValue(std::string_view s);

    // remove spaces and tabs at both ends
    std::string_view trim(std::string_view s);

    // compare ignoring upper / lower case
    bool equalsNoCase(std::string_view a, std::string_view b);

    // '0'-'9', 'a'-'f', 'A'-'F' -> 0..15 (the char must be a hex digit)
    int hexValue(unsigned char c);

}

#endif