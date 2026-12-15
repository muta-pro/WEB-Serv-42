#pragma once

#include "Tester.hpp"
#include "../harness/Harness.hpp"
#include "http/ResponseBuilder.hpp"
#include "CgiProcess.hpp"

#include <string>
#include <vector>

/*
STEP 9 - CGI output. A (Ivan) runs the script and collects everything it
prints into cgi.output(). once the script has stopped, A calls

	HttpResponse buildCgiResponse(const CgiProcess &cgi, const RouteResult &route);

and B turns the output into the answer. buildResponse never sees the
script: it can't wait for it without blocking the only thread.

first the state, then the output:
	TimedOut      504, through buildErrorResponse (the server's page)
	Failed        502, the same way
	Running       500: A called too early, the output isn't all there
	Complete      the output, read as below

the output is a header section, an empty line, then the body:
	Content-Type: text/html\r\n          the header section ends at the
	\r\n                                 FIRST "\r\n\r\n" or "\n\n" (Python's
	<h1>hi</h1>                          print writes "\n" only); no empty
	                                     line at all: 502
	each line is "Name: value"           a line ends at "\n", a "\r" before
	                                     it is dropped; spaces and tabs after
	                                     the ':' are skipped. no ':', or a
	                                     name setHeader refuses: 502
	at least one of Content-Type,        none of them: 502. names in any
	Location or Status                   case (the HeaderMap ignores it)
	Status: 404 Not Found                sets the code: three digits, 200 to
	                                     599, then the end or a space; else
	                                     502. Status itself never goes out,
	                                     and its phrase is reasonFor's, not
	                                     the script's
	Location, no Status                  302, absolute or a local path
	everything else                      passes through as the script wrote
	                                     it. its Content-Length is replaced
	                                     by toBytes, which counts the body
	the body                             every byte after the empty line,
	                                     untouched (a NUL, a "\r\n\r\n")

nothing may escape: A calls it outside buildResponse's try, like the 408.
setHeader throws on a bad name or a CR in a value, so that throw becomes
a 502 inside buildCgiResponse.

decided 2026-12-05 (handover §6, step 9; Ravi's answers):
	D1 the entry point is buildCgiResponse(cgi, route), in ResponseBuilder.hpp.
	   the shape the handover proposed; to confirm with Ivan
	D2 a local Location (a path, no http://) with no Status: 302 like an
	   absolute one, never an internal re-route (that needs the router and
	   a second request in A's loop)
	D3 a script's own error status (Status: 404 + a body): the script's
	   body goes out, not the server's error page (nginx's default)
and set with them, open to change: Running gives 500; TimedOut and Failed
ignore whatever output there is; Status takes 200-599 only (a 1xx from a
script would leave the client waiting for the real answer).

the groups:
	the state           504, 502, 500, before the output is read
	where headers end   "\r\n\r\n", "\n\n", the earlier one, none
	the body            empty, binary, every byte
	required headers    one of three, names in any case
	Status              the code, its range, the script's own page
	Location            302, or Status's code
	pass-through        the script's headers out, its Content-Length not
	nothing escapes     a bad name, an empty name, a CR: 502
	HEAD                the body's length, none of its bytes

every test gets the three pages of conf/default.conf in its sandbox, so a
502 or 504 shows the server's www/errors/50x.html, and a script's own 404
can't be the server's 404 page by accident.
*/

inline std::string	cgiStateName(CgiState state)
{
	switch (state)
	{
		case CgiState::Running:
			return ("Running");
		case CgiState::Complete:
			return ("Complete");
		case CgiState::Failed:
			return ("Failed");
		case CgiState::TimedOut:
			return ("TimedOut");
	}
	return ("?");
}

/*
one test: a script that stopped in state, having printed output, for
"METHOD /cgi-bin/hello.py" matched to location /cgi-bin/. the CgiProcess
has no child and no pipes (-1): B only reads state() and output(). then
every fact must hold, the same keys as responds() (harness/Harness.hpp).
*/
inline void	cgiResponds(Tester &t, const std::string &name, CgiState state, const std::string &output,
				const std::vector<std::string> &facts, const std::string &method = "GET")
{
	std::string	expected;

	for (const std::string &fact : facts)
		expected += (expected.empty() ? "" : "\n") + fact;
	t.test(name,
		method + " /cgi-bin/hello.py · CGI, location /cgi-bin/ · " + cgiStateName(state)
			+ " · output: " + oneLine(output),
		gives(expected), [state, output, facts, method] {
		Sandbox			box;

		box.file("www/errors/404.html", "<h1>404 page</h1>\n");
		box.file("www/errors/403.html", "<h1>403 page</h1>\n");
		box.file("www/errors/50x.html", "<h1>50x page</h1>\n");

		Site			site(defaultConfig());
		HttpRequest		req = request(method + " /cgi-bin/hello.py");
		RouteResult		route = site.route(RouteAction::CGI, req, "/cgi-bin/");
		CgiProcess		cgi(-1, -1, -1, 0);

		cgi.output() = output;
		cgi.setState(state);

		HttpResponse	response = buildCgiResponse(cgi, route);
		std::string		got;

		for (const std::string &fact : facts)
		{
			std::string	key = fact.substr(0, fact.find(" = "));
			got += (got.empty() ? "" : "\n") + key + " = " + responseFact(key, response, req, &box);
		}
		return (got);
	});
}

inline void	testCgi(Tester &t)
{
	const std::string	page = "Content-Type: text/html\r\n\r\n<h1>hi</h1>";

	/* ------------------------------------------------ the state */

	cgiResponds(t, "TimedOut: 504 with the server's 50x page", CgiState::TimedOut, "",
		{"status = 504", "wire = HTTP/1.1 504 Gateway Timeout", "body same as www/errors/50x.html = yes"});
	/* the script printed half a page, then hung: what it printed never goes out */
	cgiResponds(t, "TimedOut with half a page printed: still 504", CgiState::TimedOut,
		"Content-Type: text/html\r\n\r\n<h1>half",
		{"status = 504", "body same as www/errors/50x.html = yes", "body has half = no"});
	cgiResponds(t, "Failed: 502 with the server's 50x page", CgiState::Failed, "",
		{"status = 502", "wire = HTTP/1.1 502 Bad Gateway", "body same as www/errors/50x.html = yes"});
	/* a crash after the last line was printed: the output looks fine, the script didn't end well */
	cgiResponds(t, "Failed with a whole page printed: still 502", CgiState::Failed, page,
		{"status = 502", "body same as www/errors/50x.html = yes"});
	/* A's bug, not the script's: the answer isn't all there yet */
	cgiResponds(t, "Running: 500, A called too early", CgiState::Running, page,
		{"status = 500", "body same as www/errors/50x.html = yes"});
	cgiResponds(t, "Complete with no output at all: 502", CgiState::Complete, "",
		{"status = 502", "body same as www/errors/50x.html = yes"});

	/* ------------------------------------------------ where the headers end */

	cgiResponds(t, "headers ended by \\r\\n\\r\\n: 200, the body after it", CgiState::Complete, page,
		{"status = 200", "header Content-Type = text/html", "body = <h1>hi</h1>"});
	/* print("Content-Type: text/html") then print(): Python writes \n only */
	cgiResponds(t, "headers ended by \\n\\n (Python's print): 200 too", CgiState::Complete,
		"Content-Type: text/html\n\n<h1>hi</h1>\n",
		{"status = 200", "header Content-Type = text/html", "body = " + oneLine("<h1>hi</h1>\n")});
	/* a find("\r\n\r\n") alone would end the headers inside the body here */
	cgiResponds(t, "the earlier of the two ends the headers", CgiState::Complete,
		"Content-Type: text/plain\n\nline1\r\n\r\nline2",
		{"status = 200", "header Content-Type = text/plain", "body = " + oneLine("line1\r\n\r\nline2")});
	/* and the other way round: the \n\n is in the body */
	cgiResponds(t, "the earlier of the two, the other way round", CgiState::Complete,
		"Content-Type: text/plain\r\n\r\nline1\n\nline2",
		{"status = 200", "body = " + oneLine("line1\n\nline2")});
	cgiResponds(t, "no empty line after the headers: 502", CgiState::Complete,
		"Content-Type: text/html\r\n<h1>hi</h1>",
		{"status = 502", "body same as www/errors/50x.html = yes"});
	/* a "\r" at the end of each header line is part of the line end, not of the value */
	cgiResponds(t, "the \\r of each line end is not in the value", CgiState::Complete,
		"Content-Type: text/plain\r\nX-Script: hello\r\n\r\nok",
		{"status = 200", "header Content-Type = text/plain", "header X-Script = hello"});

	/* ------------------------------------------------ the body */

	cgiResponds(t, "headers and no body: 200, Content-Length: 0", CgiState::Complete,
		"Content-Type: text/plain\r\n\r\n",
		{"status = 200", "body size = 0", "wire header Content-Length = 0"});
	/* "a", NUL, "b", CR, LF, "c": a body read as a C string stops at the NUL */
	cgiResponds(t, "every byte of the body, a NUL included", CgiState::Complete,
		"Content-Type: application/octet-stream\r\n\r\n" + std::string("a\0b\r\nc", 6),
		{"status = 200", "body size = 6", "body = " + oneLine(std::string("a\0b\r\nc", 6)),
		 "wire header Content-Length = 6"});

	/* ------------------------------------------------ required headers */

	cgiResponds(t, "none of Content-Type, Location or Status: 502", CgiState::Complete,
		"X-Powered-By: python\r\n\r\nhi",
		{"status = 502", "body same as www/errors/50x.html = yes"});
	/* print("hello"), print(), print("world"): "hello" is no header */
	cgiResponds(t, "a header line without a ':': 502", CgiState::Complete,
		"hello\n\nworld",
		{"status = 502", "body same as www/errors/50x.html = yes"});
	cgiResponds(t, "header names in any case: content-type", CgiState::Complete,
		"content-type: text/plain\r\n\r\nhi",
		{"status = 200", "header Content-Type = text/plain", "body = hi"});
	cgiResponds(t, "header names in any case: STATUS", CgiState::Complete,
		"STATUS: 404 Not Found\r\nContent-Type: text/plain\r\n\r\nno such thing",
		{"status = 404", "header Status = (none)"});

	/* ------------------------------------------------ Status */

	/*
	D3: the script chose the page, so the server's 404 page ("<h1>404
	page</h1>") stays out of it. ("body same as" only says yes, or no with
	a reason, so it can't be expected to be a bare no: "body has" can.)
	*/
	cgiResponds(t, "Status: 404: the code, and the script's own body", CgiState::Complete,
		"Status: 404 Not Found\r\nContent-Type: text/html\r\n\r\n<p>no such user</p>",
		{"status = 404", "wire = HTTP/1.1 404 Not Found", "body = <p>no such user</p>",
		 "body has 404 page = no"});
	cgiResponds(t, "Status: 500 from the script: its body, not the 50x page", CgiState::Complete,
		"Status: 500\r\nContent-Type: text/plain\r\n\r\ndatabase down",
		{"status = 500", "body = database down"});
	cgiResponds(t, "Status never goes out as a header", CgiState::Complete,
		"Status: 201 Created\r\nContent-Type: text/plain\r\n\r\nmade",
		{"status = 201", "header Status = (none)", "headers = Content-Type"});
	cgiResponds(t, "Status alone is enough", CgiState::Complete,
		"Status: 204\r\n\r\n",
		{"status = 204", "wire = HTTP/1.1 204 No Content", "wire header Content-Length = (none)"});
	/* the code is the script's, the words are the server's: toBytes takes them from reasonFor */
	cgiResponds(t, "the script's own phrase is dropped", CgiState::Complete,
		"Status: 200 Everything Fine\r\nContent-Type: text/plain\r\n\r\nok",
		{"status = 200", "wire = HTTP/1.1 200 OK"});
	cgiResponds(t, "Status: abc: 502", CgiState::Complete,
		"Status: abc\r\nContent-Type: text/plain\r\n\r\nok",
		{"status = 502", "body same as www/errors/50x.html = yes"});
	/* three digits, 200 to 599, then the end or a space: "404x" and "4040" are not codes */
	for (const char *status : {"99", "100", "199", "600", "1234", "404x", "4040", "", "-404"})
		cgiResponds(t, std::string("Status: \"") + status + "\": 502", CgiState::Complete,
			std::string("Status: ") + status + "\r\nContent-Type: text/plain\r\n\r\nok",
			{"status = 502"});

	/* ------------------------------------------------ Location */

	cgiResponds(t, "an absolute Location, no Status: 302", CgiState::Complete,
		"Location: http://example.com/\r\n\r\n",
		{"status = 302", "wire = HTTP/1.1 302 Found", "header Location = http://example.com/"});
	/* D2: a path on this server is sent to the browser too, never fetched by the server */
	cgiResponds(t, "a local Location, no Status: 302 too", CgiState::Complete,
		"Location: /other/page\r\n\r\n",
		{"status = 302", "header Location = /other/page"});
	cgiResponds(t, "Location with a Status: Status's code", CgiState::Complete,
		"Status: 301 Moved Permanently\r\nLocation: /new/\r\n\r\n",
		{"status = 301", "header Location = /new/", "header Status = (none)"});

	/* ------------------------------------------------ pass-through */

	cgiResponds(t, "the script's other headers go out as written", CgiState::Complete,
		"Content-Type: text/html\r\nSet-Cookie: id=42\r\nX-Script: hello.py\r\n\r\nhi",
		{"status = 200", "header Set-Cookie = id=42", "header X-Script = hello.py",
		 "wire header Set-Cookie = id=42"});
	cgiResponds(t, "spaces and tabs after the ':' are skipped", CgiState::Complete,
		"Content-Type: \t  text/plain\r\nX-Script:hello\r\n\r\nhi",
		{"header Content-Type = text/plain", "header X-Script = hello"});
	/* subject §IV.3: the body ends where the output ends, whatever the script claims */
	cgiResponds(t, "the script's Content-Length never goes out: the body's own does", CgiState::Complete,
		"Content-Length: 999\r\nContent-Type: text/plain\r\n\r\nhi",
		{"status = 200", "body = hi", "wire header Content-Length = 2"});
	/* added 2026-12-15: toBytes never chunks, so the script's Transfer-Encoding is dropped too */
	cgiResponds(t, "the script's Transfer-Encoding never goes out: the body isn't chunked", CgiState::Complete,
		"Transfer-Encoding: chunked\r\nContent-Type: text/plain\r\n\r\nhi",
		{"status = 200", "body = hi", "wire header Transfer-Encoding = (none)", "wire header Content-Length = 2"});

	/* ------------------------------------------------ nothing escapes */

	/*
	setHeader throws std::invalid_argument for these. A calls
	buildCgiResponse outside any try, so a throw that escapes ends the
	server: here, the test crashes instead of passing.
	*/
	cgiResponds(t, "a header name with a space: 502, nothing escapes", CgiState::Complete,
		"Content-Type: text/plain\r\nBad Name: x\r\n\r\nhi",
		{"status = 502", "body same as www/errors/50x.html = yes"});
	cgiResponds(t, "an empty header name: 502, nothing escapes", CgiState::Complete,
		"Content-Type: text/plain\r\n: x\r\n\r\nhi",
		{"status = 502"});
	cgiResponds(t, "a CR inside a value: 502, nothing escapes", CgiState::Complete,
		"Content-Type: text/plain\r\nX-Script: a\rb\r\n\r\nhi",
		{"status = 502"});

	/* ------------------------------------------------ HEAD */

	cgiResponds(t, "HEAD: the body's Content-Length, none of its bytes", CgiState::Complete, page,
		{"status = 200", "wire header Content-Length = 11", "wire body size = 0"}, "HEAD");
}
