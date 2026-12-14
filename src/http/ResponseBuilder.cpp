#include "http/ResponseBuilder.hpp"
#include "config/LocationConfig.hpp"
#include "config/ServerConfig.hpp"
#include <stdexcept>
#include <iostream>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <map>
#include <dirent.h>
#include <algorithm>
#include <vector>
#include <cctype>
#include <cstdio>
#include <cerrno>

static const off_t LIMIT = (64*1024*1024);

/* the steps of the build path (docs/http-response-context.md §6), in order.
a static function has to sit above the function that calls it, so
buildResponse, the switch that calls every handler, comes last. */

/* ---------------------------------------------- STEP 3: static files */

static bool readFile(const std::string &path, std::string &body)
{
	int	fd = open (path.c_str(), O_RDONLY);
	if (fd == -1)
		return false;
	char	buf[4096];
	ssize_t n = read(fd, buf, sizeof(buf));
	while (n > 0)
	{
		body.append(buf, n);
		n = read(fd, buf, sizeof(buf));
	}
	close(fd);
	if (n == -1)
		return false;
	return true;
}

/* "./www/html/f.png" -> "image/png" */
static std::string mimeType(const std::string &path)
{
	static const std::map<std::string, std::string> lookupTable {
		{"html", "text/html"},
		{"css", "text/css"},
		{"txt", "text/plain"},
		{"png", "image/png"},
		{"jpg", "image/jpeg"},
		{"jpeg", "image/jpeg"},
		{"gif", "image/gif"},
		{"svg", "image/svg+xml"},
		{"pdf", "application/pdf"},
		{"json", "application/json"},
	};
	size_t slash = path.rfind('/');
	size_t dot = path.rfind('.');
	if (dot == std::string::npos || dot < slash)
		return "application/octet-stream";
	std::string ext = path.substr(dot + 1);
	auto it = lookupTable.find(ext);
	if (it != lookupTable.end())
		return (it->second);
	else
		return ("application/octet-stream");
}

static HttpResponse handleStaticFile(const HttpRequest &req, const RouteResult &route)
{
	(void)req;
	struct stat info;
	if (stat(route.filesystemPath.c_str(), &info) != 0)
		return (buildErrorResponse(404, route));
	if (!S_ISREG(info.st_mode))
		return (buildErrorResponse(403, route));
	if (access(route.filesystemPath.c_str(), R_OK) != 0)
		return (buildErrorResponse(403, route));
	if (info.st_size > LIMIT)
		return buildErrorResponse(500, route);
	std::string body;
	if(!readFile(route.filesystemPath, body))
		return buildErrorResponse(500, route);
	HttpResponse response = HttpResponse::make(200, body);
	response.setHeader("Content-Type", mimeType(route.filesystemPath));
	return response;
}

/* ---------------------------------------------- STEP 5: directories */

/* "<b>&" -> "&lt;b&gt;&amp;": a name as text on the page */
static std::string htmlEscape(const std::string &text)
{
	std::string out;
	char c;
	for (size_t i = 0; i < text.length(); i++)
	{
		c = text[i];
		if (c == '&')
			out += "&amp;";
		else if (c == '<')
			out += "&lt;";
		else if (c == '>')
			out += "&gt;";
		else if (c == '"')
			out += "&quot;";
		else
			out += c;
	}
	return out;
}

/* "a b.txt" -> "a%20b.txt": a name as a URL in a link */
static std::string percentEncode(const std::string &name)
{
	static const char HEX[] = "0123456789ABCDEF";
	std::string out;
	for (unsigned char c : name)
	{
		if (std::isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~')
			out += c;
		else
		{
			out += '%';
			out += HEX[c >> 4];
			out += HEX[c & 15];
		}
	}
	return out;
}

/* the folder dir (ends in "/") as an HTML page in `page`; false if it can't be read */
static bool listDirectory(const std::string &dir, std::string &page)
{
	DIR *d = opendir(dir.c_str());
	if (!d)
		return false;
	std::vector<std::string> folders, files;
	struct dirent *entry;
	while ((entry = readdir(d)) != NULL)
	{
		std::string name = entry->d_name;
		if (name[0] == '.')
			continue;
		struct stat info;
		if (stat((dir + name).c_str(), &info) == 0 && S_ISDIR(info.st_mode))
			folders.push_back(name);
		else
			files.push_back(name);
	}
	closedir(d);
	std::sort(folders.begin(), folders.end());
	std::sort(files.begin(), files.end());
	page += "<html><head><title>Index</title></head><body><h1>Index</h1>";
	page += "<a href=\"../\">../</a><br>";
	for (const std::string &name : folders)
		page += "<a href=\"" + percentEncode(name) + "/\">" + htmlEscape(name) + "/</a><br>";
	for (const std::string &name : files)
		page += "<a href=\"" + percentEncode(name) + "\">"  + htmlEscape(name) + "</a><br>";
	page += "</body></html>";
	return true;
}

static HttpResponse handleDirectory(const HttpRequest &req, const RouteResult &route)
{
	if (req.path.empty() || req.path.back() != '/')
	{
		std::string location = req.path + "/" + (req.query.empty() ? "" : "?" + req.query);
		HttpResponse r = HttpResponse::make(301, "<html><body><h1>301 Moved Permanently</h1></body></html>");
		r.setHeader("Location", location);
		r.setHeader("Content-Type", "text/html");
		return r;
	}
	struct stat info;
	if (stat(route.filesystemPath.c_str(), &info) != 0)
		return (buildErrorResponse(404, route));
	std::string dir = route.filesystemPath;
	if (dir.back() != '/')
		dir += '/';
	std::string indexPath = dir + route.loc->index;
	if (stat(indexPath.c_str(), &info) == 0)
	{
		RouteResult asFile = route;
		asFile.filesystemPath = indexPath;
		return handleStaticFile(req, asFile);
	}
	if (!route.loc->autoindex)
		return buildErrorResponse(403, route);
	if (access(dir.c_str(), R_OK) != 0)
		return buildErrorResponse(403, route);
	std::string page;
	if (!listDirectory(dir, page))
		return buildErrorResponse(500, route);
	HttpResponse r = HttpResponse::make(200, page);
	r.setHeader("Content-Type", "text/html");
	return r;
}

/* ---------------------------------------------- STEP 6: redirects */

static HttpResponse handleRedirect(const HttpRequest &req, const RouteResult &route)
{
	(void)req;
	std::string page = "<html><body><h1>" + std::to_string(route.StatusCode)
		+ " " + HttpResponse::reasonFor(route.StatusCode) + "</h1></body></html>";
	HttpResponse r = HttpResponse::make(route.StatusCode, page);
	r.setHeader("Location", route.redirectLocation);
	r.setHeader("Content-Type", "text/html");
	return r;
}

/* ---------------------------------------------- STEP 7: error pages */

/* "/errors/404.html" -> location /errors/; nullptr when no location claims the URI */
static const LocationConfig *matchLocation(const ServerConfig &server, const std::string &uri)
{
	const LocationConfig *bestMatch = nullptr;
	for (size_t i = 0; i < server.locations.size(); i++)
	{
		if (uri.compare(0, server.locations[i].path.size(), server.locations[i].path) == 0)
		{
			if (!bestMatch)
				bestMatch = &server.locations[i];
			else
			{
				if (bestMatch->path.size() < server.locations[i].path.size())
					bestMatch = &server.locations[i];
			}
		}
	}
	return bestMatch;
}

/* the file at path into body; false unless it's a readable regular file within the limit */
static bool loadPage(const std::string &path, std::string &body)
{
	struct stat info;
	if (stat(path.c_str(), &info) != 0)
		return false;
	if (!S_ISREG(info.st_mode))
		return false;
	if (access(path.c_str(), R_OK) != 0)
		return false;
	if (info.st_size > LIMIT)
		return false;
	return readFile(path, body);
}

/* HttpMethod::Post -> "POST" */
static std::string methodName(HttpMethod method)
{
	switch (method)
	{
		case HttpMethod::Delete:
			return ("DELETE");
		case HttpMethod::Head:
			return ("HEAD");
		case HttpMethod::Post:
			return ("POST");
		case HttpMethod::Get:
			return ("GET");
		case HttpMethod::Unknown:
			return ("");
	}
	return ("");
}

/* {Get, Head} -> "GET, HEAD" */
static std::string allowList(const LocationConfig &loc)
{
	std::string allowList;
	for (HttpMethod method : loc.allowedMethods)
	{
		if (!allowList.empty())
			allowList += ", ";
		allowList += methodName(method);
	}
	return allowList;
}

/* the server's page for code, or the built-in one. no Allow, no Connection yet */
static HttpResponse errorPageOrBuiltIn(int code, const RouteResult &route)
{
	if (!route.server)
		return HttpResponse::makeError(code);
	std::string	uri = route.server->errorPageUri(code);
	if (uri.empty())
		return HttpResponse::makeError(code);
	const LocationConfig *errorLocation = matchLocation(*route.server, uri);
	if(!errorLocation)
		return HttpResponse::makeError(code);
	std::string filePath = resolvePath(*errorLocation, uri);
	std::string page;
	if(!loadPage(filePath, page))
		return HttpResponse::makeError(code);
	HttpResponse response = HttpResponse::make(code, page);
	response.setHeader("Content-Type", mimeType(filePath));
	return response;
}

/* the error answer: the server's page (or the built-in one), then the headers
every error needs. */
HttpResponse buildErrorResponse(int statusCode, const RouteResult &route)
{
	HttpResponse response = errorPageOrBuiltIn(statusCode, route);
	if (statusCode == 405 && route.loc)
		response.setHeader("Allow", allowList(*route.loc));
	if (statusCode == 400 || statusCode == 408 || statusCode == 413)
		response.setHeader("Connection", "close");
	return response;
}

/* ---------------------------------------------- STEP 8: DELETE and uploads */

static HttpResponse handleDeleteResource(const HttpRequest &req, const RouteResult &route)
{
	(void)req;
	struct stat info;
	if (stat(route.filesystemPath.c_str(), &info) != 0)
		return (buildErrorResponse(404, route));
	if (!S_ISREG(info.st_mode))
		return (buildErrorResponse(403, route));
	if (std::remove(route.filesystemPath.c_str()) != 0)
	{
		if (errno == EACCES || errno == EPERM)
			return (buildErrorResponse(403, route));
		if (errno == ENOENT)
			return (buildErrorResponse(404, route));
		return (buildErrorResponse(500, route));
	}
	return (HttpResponse::make(204));
}

/* ---------------------------------------------- STEP 8 skeleton
the helpers of handleUpload, in the order they must appear (a static
function has to sit above the function that calls it).

each one is wrapped in #if 0 ... #endif, as in step 7: the build stays
green while the body is only comments. delete the two lines when you write
that function. the rules and D1-D7: tests/ResponseBuilder/sections/08_upload.hpp.

useful link for the exam https://rank05.42exam.net/?track=legacy

the body is binary: use std::string's find, substr, compare and size only.
never c_str(), strlen or strcpy on it: they stop at the first NUL byte.

	handleUpload
	  boundaryOf        415 / 400
	    lowercase
	  findFilePart      400
	    filenameOf
	  safeName          400
	  joinPath
	  saveFile          409 / 500
	    writeAll
	  percentEncode, make, buildErrorResponse   (you have these)
*/

/* "Multipart/Form-Data" -> "multipart/form-data" */
static std::string lowercase(const std::string &text)
{
	std::string copy = text;
	for (size_t i = 0; i < copy.size(); i++)
		copy[i] = std::tolower(static_cast<unsigned char>(copy[i]));
	return copy;
}

/* "multipart/form-data; boundary=XyZ" -> 0, and boundary is "XyZ". 415 or 400 when it can't be used */
static int boundaryOf(const std::string &contentType, std::string &boundary)
{
	size_t pos = contentType.find(';');
	std::string mediaType = contentType.substr(0, pos);
	if (lowercase(mediaType) != "multipart/form-data")
		return 415;
	if (pos == std::string::npos)
		return 400;
	std::string contentTypeLow = lowercase(contentType);
	size_t posBoundary = contentTypeLow.find("boundary=", pos);
	if (posBoundary == std::string::npos)
		return 400;
	size_t start = posBoundary + 9;
	size_t end;
	if (start < contentType.size() && contentType[start] == '"')
	{
		start++;
		end = contentType.find("\"", start);
		if (end == std::string::npos)
			return 400;
	}
	else
		end = contentType.find(";", start);
	boundary = contentType.substr(start, end - start);
	if (boundary.empty())
		return 400;
	return 0;
}

/* a part's headers -> "cat.png", from filename="cat.png"; false when there is none */
static bool filenameOf(const std::string &headers, std::string &filename)
{
	size_t pos = headers.find("filename=\"");
	if (pos == std::string::npos)
		return false;
	size_t start = pos + 10;
	size_t end = headers.find("\"", start);
	if (end == std::string::npos)
		return false;
	filename = headers.substr(start, end - start);
	return true;
}

/* the first part with a filename: its name and its bytes. false if there is none, or the body is broken */
static bool findFilePart(const std::string &body, const std::string &boundary,
	std::string &filename, std::string &content)
{
	std::string delimiter = "--" + boundary;
	size_t pos = body.find(delimiter);
	if (pos == std::string::npos)
		return false;
	pos += delimiter.size();
	if (body.compare(pos, 2, "\r\n") != 0)
		return false;
	else
		pos += 2;
	while (true)
	{
		size_t headersEnd = body.find("\r\n\r\n", pos);
		if (headersEnd == std::string::npos)
			return false;
		size_t bytesStart = headersEnd + 4;
		size_t bytesEnd = body.find("\r\n" + delimiter, bytesStart);
		if (bytesEnd == std::string::npos)
			return false;
		std::string headers = body.substr(pos, headersEnd - pos);
		if (filenameOf(headers, filename))
		{
			content = body.substr(bytesStart, bytesEnd - bytesStart);
			return true;
		}
		else
			pos = bytesEnd + 2 + delimiter.size();
		if (body.compare(pos, 2, "--") == 0)
			return false;
		if (body.compare(pos, 2, "\r\n") != 0)
			return false;
		pos += 2;
	}
	// the delimiter is "--" + boundary. the body is
	//   --XyZ\r\n  headers \r\n\r\n  bytes  \r\n--XyZ\r\n  next part ...  \r\n--XyZ--\r\n
	// 1. find the first delimiter. none -> false. move past it and the "\r\n" after it
	// 2. loop over the parts:
	// 3.   the part's headers end at the next "\r\n\r\n". none -> false
	// 4.   its bytes start right after those 4 bytes, and end where the next
	//      "\r\n" + delimiter starts. none -> false (the body was cut short).
	//      that "\r\n" belongs to the delimiter, not to the file
	// 5.   filenameOf(the headers) finds one -> store the name and the bytes, return true
	// 6.   no filename: move past "\r\n" + delimiter. "--" follows -> that was the
	//      last part, return false. "\r\n" follows -> move past it, next part.
	//      anything else -> false
}

#if 0
/* "../../www/html/index.html" -> "index.html"; false for "", ".", ".." or a control byte */
static bool safeName(const std::string &filename, std::string &name)
{
	// 1. keep what comes after the last '/' or '\' (std::string::find_last_of takes
	//    both at once: "/\\"). none: keep all of it
	// 2. "", "." or ".." -> false ("dir/" leaves "", "a/.." leaves "..")
	// 3. any byte below 0x20, or 0x7f -> false (as unsigned char)
	// 4. store it in name, return true
}
#endif

#if 0
/* "./www/uploads" + "cat.png" -> "./www/uploads/cat.png" */
static std::string joinPath(const std::string &folder, const std::string &name)
{
	// 1. folder, a '/' unless folder already ends in one, then name
}
#endif

#if 0
/* all of bytes into fd; false if a write() fails */
static bool writeAll(int fd, const std::string &bytes)
{
	// 1. how much is written so far, from 0
	// 2. while that is below bytes.size():
	// 3.   write() from bytes.data() + written, as many as are left. the result is
	//      an ssize_t
	// 4.   -1 -> false. no errno after a write (the subject)
	// 5.   add what it wrote: like read(), a write() may do less than asked
	// 6. return true
}
#endif

#if 0
/* bytes into a new file at path: 201, 409 if something is there already, 500 if it can't be written */
static int saveFile(const std::string &path, const std::string &bytes)
{
	// 1. open path with O_WRONLY | O_CREAT | O_EXCL, mode 0644.
	//    O_EXCL: open fails when anything is there, a folder too. nothing is overwritten
	// 2. -1: errno EEXIST -> 409, anything else -> 500 (errno is allowed after open)
	// 3. writeAll, then close the fd whatever writeAll said
	// 4. writeAll failed -> std::remove(path): half a file is not a file. 500
	// 5. return 201
}
#endif

/* ---------------------------------------------- STEP 8 skeleton, handleUpload
every "-> code" below is return buildErrorResponse(code, route). */
static HttpResponse handleUpload(const HttpRequest &req, const RouteResult &route)
{
	if (!route.loc || !route.loc->acceptsUploads())
		return buildErrorResponse(403, route);
	std::string boundary;
	int code = boundaryOf(std::string(req.header("Content-Type")), boundary);
	if (code != 0)
		return buildErrorResponse(code, route);
	std::string filename, content;
	if(!findFilePart(req.body, boundary, filename, content))
		return buildErrorResponse(400, route);
	// 4. safeName(the filename) false -> 400
	// 5. saveFile(joinPath(uploadStore, the name), the bytes). not 201 -> that code
	// 6. 201 with a short page like handleRedirect's ("<h1>201 Created</h1>", from
	//    reasonFor), Content-Type: text/html,
	//    Location: route.loc->path + percentEncode(the name)
	// and in HttpResponse.cpp's table: {415, "Unsupported Media Type"}
	// delete the three lines below when you write it
	throw std::runtime_error("not implemented yet");
}

/* ---------------------------------------------- STEP 9: CGI output
tests: tests/ResponseBuilder/sections/09_cgi.hpp (`make cgi`),
its header comment has every rule.

A runs the script, collects what it prints, and calls buildCgiResponse once
it has stopped. buildResponse never gets the output, so the handleCGI stub
below stays as it is for now.

the helpers sit above the function that calls them. their names all start
with cgi, so none can clash with a helper of step 8.

	buildCgiResponse
	  buildErrorResponse      504, 502, 500
	  cgiHeaderEnd            where the header section ends
	  cgiSetHeaders           one setHeader per header line
	  cgiStatusCode           "404 Not Found" -> 404

no lowercase helper: response.headers is a HeaderMap, so
response.hasHeader("Status") finds "STATUS" and "status" too.
*/

static HttpResponse handleCGI(const HttpRequest &req, const RouteResult &route)
{
	(void)req;
	(void)route;
	throw std::runtime_error("not implemented yet");
}

/* where the header section ends: the earlier of "\r\n\r\n" and "\n\n", or
npos when there is neither. sepLength gets the length of the one found (4 or
2), so the caller knows where the body starts. */
static size_t cgiHeaderEnd(const std::string &out, size_t &sepLength)
{
	size_t crlf = out.find("\r\n\r\n");
	size_t lf = out.find("\n\n");
	if (crlf == std::string::npos && lf == std::string::npos)
		return std::string::npos;
	if (crlf < lf)
	{
		sepLength = 4;
		return crlf;
	}
	sepLength = 2;
	return lf;
}

/* the header section, one line at a time, into response with setHeader.
false on a line with no ':'. setHeader's own throw (a bad name, a CR in a
value) is left to go up: buildCgiResponse catches it. */
static bool cgiSetHeaders(const std::string &block, HttpResponse &response)
{
	size_t start = 0;
	while (start < block.size())
	{
		size_t end = block.find('\n', start);
		std::string line = block.substr(start, end - start);
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		size_t colon = line.find(':');
		if (colon == std::string::npos)
			return false;
		size_t valueStart = line.find_first_not_of(" \t", colon + 1);
		if (valueStart == std::string::npos)
			response.setHeader(line.substr(0 ,colon), "");
		else
			response.setHeader(line.substr(0 ,colon), line.substr(valueStart));
		if (end == std::string::npos)
			break;
		start = end + 1;
	}
	return true;
}

/* "404 Not Found" -> 404. -1 unless it starts with three digits that make
200 to 599, followed by the end or a space. */
static int cgiStatusCode(const std::string &value)
{
	if (value.size() < 3)
		return -1;
	for (size_t i = 0; i < 3; i++)
	{
		if (!std::isdigit(static_cast<unsigned char>(value[i])))
			return -1;
	}
	if (value.size() > 3 && value[3] != ' ')
		return -1;
	int code = (value[0] - '0') * 100 + (value[1] - '0') * 10 + (value[2] - '0');
	if (code < 200 || code > 599)
		return -1;
	return code;
}

/* the script's output as the answer, or 504, 502, 500. never throws: A calls
it outside any try. */
HttpResponse buildCgiResponse(const CgiProcess &cgi, const RouteResult &route)
{
	switch (cgi.state())
	{
		case CgiState::Complete:
			break;
		case CgiState::Failed:
			return buildErrorResponse(502, route);
		case CgiState::Running:
			return buildErrorResponse(500, route);
		case CgiState::TimedOut:
			return buildErrorResponse(504, route);
	}
	const std::string &out = cgi.output();
	size_t sepLength = 0;
	size_t end = cgiHeaderEnd(out, sepLength);
	if (end == std::string::npos)
		return buildErrorResponse(502, route);
	HttpResponse response = HttpResponse::make(200, out.substr(end + sepLength));
	try
	{
		if(!cgiSetHeaders(out.substr(0, end), response))
			return buildErrorResponse(502, route);
	}
	catch(const std::exception&)
	{
		return buildErrorResponse(502, route);
	}
	if (!response.hasHeader("Content-Type") && !response.hasHeader("Location")
		&& !response.hasHeader("Status"))
		return buildErrorResponse(502, route);
	if (response.hasHeader("Status"))
	{
		int code = cgiStatusCode(response.getHeader("Status"));
		if (code == -1)
			return buildErrorResponse(502, route);
		response.statusCode = code;
		response.headers.erase("Status");
	}
	else if (response.hasHeader("Location"))
		response.statusCode = 302;
	return response;
}

/* ---------------------------------------------- STEP 2: the switch */

/*a switch on route.action with a stub per case, no default, so if Paola adds an
unknown RouteAction it will error, and one try/catch of std::exception answering
makeError(500).
*/
HttpResponse buildResponse(const HttpRequest &req, const RouteResult &route)
{
	try
	{
		if (route.loc && route.loc->internalOnly)
			return buildErrorResponse(404, route);
		switch (route.action)
		{
			case RouteAction::CGI:
				return (handleCGI(req, route));
			case RouteAction::DeleteResource:
				return (handleDeleteResource(req, route));
			case RouteAction::Directory:
				return (handleDirectory(req, route));
			case RouteAction::Redirect:
				return (handleRedirect(req, route));
			case RouteAction::StaticFile:
				return (handleStaticFile(req, route));
			case RouteAction::Upload:
				return (handleUpload(req, route));
			case RouteAction::Error:
				return (buildErrorResponse(route.StatusCode, route));
		}
	}
	catch(const std::exception& e)
	{
		std::cerr << "buildResponse: " << e.what() << '\n';
		return HttpResponse::makeError(500);
	}
	return HttpResponse::makeError(500);
}
