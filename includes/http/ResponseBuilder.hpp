#ifndef RESPONSEBUILDER_HPP
#define RESPONSEBUILDER_HPP

#include "HttpRequest.hpp"
#include "HttpResponse.hpp"
#include "RouteResult.hpp"
#include "CgiProcess.hpp"

/* the answer to one routed request: a file, a folder (listing or redirect),
   a redirect, an upload, a DELETE or an error page. it never throws: anything
   a handler throws becomes the built-in 500. CGI goes to buildCgiResponse. */
HttpResponse buildResponse(const HttpRequest &req, const RouteResult &route);
/* the answer for an error code: the server's error_page for it if one is
   configured and readable, else the built-in page, plus the headers some
   errors need (Allow on 405, Connection: close). it never throws: A calls it
   directly, outside any try, for a 408. */
HttpResponse buildErrorResponse(int statusCode, const RouteResult &route);
/* A calls it once the script has stopped (cgi.state() is no longer Running).
   it never throws: A calls it outside any try. */
HttpResponse buildCgiResponse(const CgiProcess &cgi, const RouteResult &route);

#endif
