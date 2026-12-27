#include "http/HttpSyntax.hpp"

#include <cctype>
#include <cstddef>

/*
 Only used by isToken(): `static` keeps it private to this file.
*/
static bool isTokenChar(unsigned char c)
{
    if (std::isalnum(c))
        return true;
    switch (c)
    {
        case '!': case '#': case '$': case '%': case '&': case '\'':
        case '*': case '+': case '-': case '.': case '^': case '_':
        case '`': case '|': case '~':
            return true;
        default:
            return false;
    }
}

namespace HttpSyntax {

bool isToken(std::string_view s)
{
    if (s.empty())
        return false;
    for (char c : s)
        if (!isTokenChar(static_cast<unsigned char>(c)))
            return false;
    return true;
}

bool isValidTarget(std::string_view s)
{
    if (s.empty() || s[0] != '/')
        return false;
    for (char c : s)
    {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc <= 0x20 || uc >= 0x7F || uc == '#')
            return false;
    }
    return true;
}

bool looksLikeHttpVersion(std::string_view v)
{
    return v.size() == 8 && v.substr(0, 5) == "HTTP/"
        && std::isdigit(static_cast<unsigned char>(v[5])) && v[6] == '.'
        && std::isdigit(static_cast<unsigned char>(v[7]));
}

bool isValidHeaderValue(std::string_view s)
{
    for (char c : s)
    {
        const unsigned char uc = static_cast<unsigned char>(c);
        if ((uc < 0x20 && uc != '\t') || uc == 0x7F)
            return false;
    }
    return true;
}

std::string_view trim(std::string_view s)
{
    std::size_t start = 0;
    std::size_t end = s.size();
    while (start < end && (s[start] == ' ' || s[start] == '\t'))
        ++start;
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t'))
        --end;
    return s.substr(start, end - start);
}

bool equalsNoCase(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i]))
            != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    return true;
}

int hexValue(unsigned char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    return std::tolower(c) - 'a' + 10;
}

}
