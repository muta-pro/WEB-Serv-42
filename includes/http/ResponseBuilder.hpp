#ifndef RESPONSEBUILDER_HPP
#define RESPONSEBUILDER_HPP

#include "HttpRequest.hpp"
#include "HttpResponse.hpp"
#include "RouteResult.hpp"
#include "CgiProcess.hpp"

HttpResponse buildResponse(const HttpRequest &req, const RouteResult &route);
HttpResponse buildErrorResponse(int statusCode, const RouteResult &route);
/* A calls it once the script has stopped (cgi.state() is no longer Running).
   it never throws: A calls it outside any try. */
HttpResponse buildCgiResponse(const CgiProcess &cgi, const RouteResult &route);

#endif
