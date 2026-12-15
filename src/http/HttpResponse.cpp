#include "http/HttpResponse.hpp"
#include <stdexcept>
#include <utility>
#include <ctime>

std::string HttpResponse::reasonFor(int code)
{
	static const std::map<int, std::string> lookupTable{
		{200, "OK"},
		{201, "Created"},
		{204, "No Content"},
		{301, "Moved Permanently"},
		{302, "Found"},
		{303, "See Other"},
		{304, "Not Modified"},
		{307, "Temporary Redirect"},
		{308, "Permanent Redirect"},
		{400, "Bad Request"},
		{403, "Forbidden"},
		{404, "Not Found"},
		{405, "Method Not Allowed"},
		{408, "Request Timeout"},
		{409, "Conflict"},
		{411, "Length Required"},
		{413, "Content Too Large"},
		{414, "URI Too Long"},
		{415, "Unsupported Media Type"},
		{431, "Request Header Fields Too Large"},
		{500, "Internal Server Error"},
		{501, "Not Implemented"},
		{502, "Bad Gateway"},
		{504, "Gateway Timeout"},
		{505, "HTTP Version Not Supported"}};
	auto it = lookupTable.find(code);
	if (it != lookupTable.end())
		return (it->second);
	else
		return ("");
}

HttpResponse HttpResponse::make(int code, std::string body)
{
	HttpResponse response;
	response.body = std::move(body);
	response.statusCode = code;
	return response;
}

static std::string errorPage(int code)
{
	std::string defaultPage = R"(<html><body><h1>)" + std::to_string(code) + " "
		+ HttpResponse::reasonFor(code) + R"(</h1></body></html>)";
	return defaultPage;
}

HttpResponse HttpResponse::makeError(int code)
{
	HttpResponse response = make(code, errorPage(code));
	response.setHeader("Content-Type", "text/html");
	return response;
}

void HttpResponse::setHeader(const std::string &name, const std::string &value)
{
	if (name.empty() || name.find_first_of(" \t\r\n:") != std::string::npos
		|| value.find_first_of("\r\n") != std::string::npos)
	{
		throw std::invalid_argument("invalid HTTP header");
	}
	headers[name] = value;
}

std::string HttpResponse::getHeader(const std::string &name) const
{
	auto it = headers.find(name);
	if (it != headers.end())
		return (it->second);
	else
		return ("");
}

bool HttpResponse::hasHeader(const std::string &name) const
{
	auto it = headers.find(name);
	return it != headers.end();
}

static std::string httpDate(std::time_t when)
{
	std::tm *parts = std::gmtime(&when);
	char	buf[64];
	std::strftime(buf, sizeof(buf), "%a, %d %b %Y %H:%M:%S GMT", parts);
	return std::string(buf);
}

/*	toBytes: the only place a response becomes bytes. It reads no config and
	no files, and works on a copy of the headers.

	Content-Length: 1xx, 204 and 304 carry no body and no Content-Length.
	Every other response gets exactly one, counted from the body; one the
	response already had is dropped. A HEAD request keeps the headers,
	Content-Length included, and drops the body.

	Date (from httpDate, always GMT, RFC 9110 §6.6.1) and Server: webserv go on
	every response. Like Content-Length, they replace whatever the response
	already had, so a CGI script's own Date or Server never goes out.

	Connection: toBytes never adds it. buildErrorResponse sets "close" on 408
	and on every code the parser stops on (400, 413, 414, 431, 505). For every
	other response the caller decides keep-alive or close from the request and
	sets it before calling toBytes, without overwriting a "close" that is
	already there, and closes the socket after sending one. Still to agree with
	Ivan.

	Header injection: setHeader throws std::invalid_argument on CR or LF in a
	value. buildResponse's catch turns that into a 500, and buildCgiResponse
	answers 502 for a header line it refuses. headers is a public map, though,
	and headers["X"] = ... skips that check, so B's code only uses setHeader.

	No chunked transfer encoding: the whole body is in a std::string, so toBytes
	always knows its length. CGI output without a Content-Length is read to EOF
	first (subject §IV.3), then counted. A Transfer-Encoding the response
	already had (a CGI script may print one) is dropped: next to the
	Content-Length, it would make the client read the body as chunks.
*/
std::string toBytes(const HttpResponse& response, bool headRequest)
{
	HeaderMap headers = response.headers;

	const bool statusAllowsBody = !(response.statusCode >= 100 && response.statusCode < 200)
		&& response.statusCode != 204 && response.statusCode != 304;

	headers.erase("Content-Length");
	headers.erase("Transfer-Encoding");
	headers["Date"] = httpDate(std::time(nullptr));
	headers["Server"] = "webserv";
	if (statusAllowsBody)
	{
		headers["Content-Length"] = std::to_string(response.body.size());
	}
	std::string reason = HttpResponse::reasonFor(response.statusCode);
	if (reason.empty())
		reason = "Unknown";

	std::string output;
	output += "HTTP/1.1 ";
	output += std::to_string(response.statusCode);
	output += " ";
	output += reason;
	output += "\r\n";

	for (const auto& header : headers)
	{
		output += header.first;
		output += ": ";
		output += header.second;
		output += "\r\n";
	}
	output += "\r\n";
	if (statusAllowsBody && !headRequest) {
		output += response.body;
	}
	return output;
}
