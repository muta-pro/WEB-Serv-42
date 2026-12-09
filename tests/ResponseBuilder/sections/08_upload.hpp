#pragma once

#include "Tester.hpp"
#include "../harness/Harness.hpp"
#include "http/ResponseBuilder.hpp"
#include "03_static.hpp"	// everyByte(), patterned(size)

#include <string>
#include <vector>

/*
STEP 8 - DELETE, then Upload: the two handlers that change the disk.

DELETE (route.filesystemPath, e.g. ./www/uploads/cat.png), decided before
anything is removed:
	stat() fails                               404
	not a regular file (a folder, a FIFO)      403   never recursive. remove() on an
	                                                 EMPTY folder is rmdir(): check first
	the folder may not be changed              403   removing a file changes its folder,
	                                                 not the file: access(parent, W_OK |
	                                                 X_OK) before std::remove(), or errno
	                                                 EACCES / EPERM after it
	std::remove() fails otherwise              500   (ENOENT after it: gone meanwhile, 404)
	otherwise                                  204   no body; toBytes sends no length

errno: the subject forbids reading it only after a read() or a write().
after stat(), open() or std::remove() it may be read.

Upload (POST, multipart/form-data, as curl -F and browsers send it):
	Content-Type isn't multipart/form-data     415 Unsupported Media Type
	no boundary=, or the body doesn't hold     400 (Connection: close, from step 7)
	one whole part with a file name
	the file name, last path part (after the   400 if it's "", "." or "..", or has
	last '/' or '\')                           a control byte
	loc->uploadStore is empty                  403   uploads refused here
	uploadStore/name already exists            409   open(O_CREAT | O_EXCL) fails with
	                                                 errno EEXIST: one call, no race, and
	                                                 nothing is ever overwritten
	open() fails otherwise, or a write() does  500   and a half-written file is removed.
	                                                 after write(), no errno: -1 is enough
	otherwise                                  201   Location: loc->path + percentEncode(name)

the body, as curl sends it (the boundary is the Content-Type's, the
delimiter in the body is "--" + boundary):

	--XyZ\r\n
	Content-Disposition: form-data; name="file"; filename="cat.png"\r\n
	Content-Type: image/png\r\n
	\r\n                                 <- the part's headers end here
	png                                  <- the file: these bytes and nothing else
	\r\n--XyZ--\r\n                      <- the \r\n belongs to the delimiter

the file is binary: NUL bytes, "--", "\r\n--" and "\r\n\r\n" can all be in
it. only the full "\r\n--" + boundary ends it.

decided 2026-12-03 (handover §6, step 8):
	D1 std::remove(), after the S_ISREG check
	D2 DELETE needs W and X on the parent folder, not the file: 403 without
	   them, found by access(parent) before or errno after std::remove();
	   any other failure 500
	D3 uploads go to loc->uploadStore, never to route.filesystemPath (what
	   that means for an Upload is still open with Paola). empty: 403
	D4 a name that is taken: 409, never overwrite. replacing a file is
	   DELETE, then POST
	D5 not multipart/form-data: 415. multipart but broken: 400
	D6 one file per request: the first part with a filename; the rest are
	   ignored
	D7 201 with Location: loc->path + percentEncode(name) (right while
	   upload_store is the location's root, as in conf/default.conf), and a
	   short HTML page, Content-Type: text/html

the groups:
	DELETE              t12 t13, folders, FIFOs, whose permission counts, the page
	the cards           t9 t10 t11, as on the pipeline page
	the bytes           the CRLF trap, curl's own bytes, binary, empty, 1 MiB
	the boundary        quoted, with another parameter, any case
	the file name       folders, '\', and the names refused
	which part          fields, two files, any field name
	refused             415 and 400, and nothing saved
	where it goes       upload_store, not filesystemPath; none, missing, read-only
	the answer          201, Location encoded, the page
	the done check      upload, DELETE at its Location, DELETE again
	file descriptors    none left open

a saved file's bytes are checked with the content fact (harness/Harness.hpp),
written out the way body is: "png\r\n" shows as png\r\n.
*/

/* one part with a file, as curl -F writes it: its headers, an empty line, its bytes */
inline std::string	filePart(const std::string &filename, const std::string &bytes,
						const std::string &field = "file", const std::string &type = "application/octet-stream")
{
	return ("Content-Disposition: form-data; name=\"" + field + "\"; filename=\"" + filename + "\"\r\n"
		"Content-Type: " + type + "\r\n\r\n" + bytes);
}

/* one part without a file: a form field */
inline std::string	fieldPart(const std::string &name, const std::string &value)
{
	return ("Content-Disposition: form-data; name=\"" + name + "\"\r\n\r\n" + value);
}

/* --boundary\r\n part \r\n ... --boundary--\r\n */
inline std::string	multipart(const std::vector<std::string> &parts, const std::string &boundary = "XyZ")
{
	std::string	body;

	for (const std::string &part : parts)
		body += "--" + boundary + "\r\n" + part + "\r\n";
	return (body + "--" + boundary + "--\r\n");
}

/* POST /upload/ with this body and no Content-Type, routed as an Upload to location /upload/, www/ on disk */
inline Scene	posted(const std::string &body)
{
	return (Scene("POST /upload/").body(body).route(RouteAction::Upload, "/upload/").www());
}

/* the same, as multipart/form-data with this boundary */
inline Scene	upload(const std::string &body, const std::string &boundary = "XyZ")
{
	return (posted(body).header("Content-Type", "multipart/form-data; boundary=" + boundary));
}

/* the request posted() and upload() make, for a t.test */
inline HttpRequest	uploadRequest(const std::string &body)
{
	HttpRequest	req = request("POST /upload/");

	req.headers["Content-Type"] = "multipart/form-data; boundary=XyZ";
	req.body = body;
	return (req);
}

/* a config of conf/default.conf's shape around one /upload/ block */
inline std::string	uploadConfig(const std::string &block)
{
	return ("server { listen 8080; root ./www/html; location / { } location /upload/ { " + block + " } }");
}

inline void	testUpload(Tester &t)
{
	const std::string	cat = multipart({filePart("cat.png", "png", "file", "image/png")});

	/* ------------------------------------------------ DELETE */

	responds(t, "t12 · DELETE removes the file: 204, no body, no Content-Length",
		Scene("DELETE /upload/cat.png").route(RouteAction::DeleteResource, "/upload/")
			.file("www/uploads/cat.png", "png"),
		{"status = 204", "wire = HTTP/1.1 204 No Content", "body = (empty)",
		 "wire header Content-Length = (none)", "wire body size = 0",
		 "disk www/uploads/cat.png = missing"});
	responds(t, "t12 · DELETE on a file that is gone: 404",
		Scene("DELETE /upload/cat.png").route(RouteAction::DeleteResource, "/upload/")
			.dir("www/uploads"),
		{"status = 404"});
	responds(t, "t13 · DELETE on a folder: 403, and it stays, with what's in it",
		Scene("DELETE /upload/").route(RouteAction::DeleteResource, "/upload/")
			.file("www/uploads/cat.png", "png"),
		{"status = 403", "disk www/uploads = folder", "disk www/uploads/cat.png = file, 3 bytes"});
	/* the trap: std::remove() on an empty folder is rmdir(), and it succeeds */
	responds(t, "an EMPTY folder: 403, and it stays",
		Scene("DELETE /upload/old/").route(RouteAction::DeleteResource, "/upload/")
			.dir("www/uploads/old"),
		{"status = 403", "disk www/uploads/old = folder"});
	responds(t, "an empty folder named without its slash: 403, and it stays",
		Scene("DELETE /upload/old").route(RouteAction::DeleteResource, "/upload/")
			.dir("www/uploads/old"),
		{"status = 403", "disk www/uploads/old = folder"});
	responds(t, "a FIFO: 403, and it stays",
		Scene("DELETE /upload/pipe").route(RouteAction::DeleteResource, "/upload/")
			.fifo("www/uploads/pipe"),
		{"status = 403", "disk www/uploads/pipe = fifo"});
	/* the file's own mode doesn't matter: the folder is what changes. rm asks, the system doesn't */
	responds(t, "a file nobody may read or write, in a writable folder: 204",
		Scene("DELETE /upload/cat.png").route(RouteAction::DeleteResource, "/upload/")
			.file("www/uploads/cat.png", "png", 0000),
		{"status = 204", "disk www/uploads/cat.png = missing"});
	if (Sandbox::asRoot())
		t.known("running as root: access() ignores the mode, so this can't fail for the right reason");
	responds(t, "a file in a folder the server may not write to: 403, and it stays",
		Scene("DELETE /upload/cat.png").route(RouteAction::DeleteResource, "/upload/")
			.file("www/uploads/cat.png", "png").dir("www/uploads", 0555),
		{"status = 403", "disk www/uploads/cat.png = file, 3 bytes"});
	/* the errors go through buildErrorResponse, so the server's pages apply */
	responds(t, "DELETE's 404 gets the server's page",
		Scene("DELETE /upload/cat.png").route(RouteAction::DeleteResource, "/upload/").www(),
		{"status = 404", "body same as www/errors/404.html = yes"});
	responds(t, "DELETE's 403 gets the server's page",
		Scene("DELETE /upload/").route(RouteAction::DeleteResource, "/upload/").www(),
		{"status = 403", "body same as www/errors/403.html = yes"});
	t.test("t12 · the same DELETE twice: 204, then 404", "DELETE /upload/cat.png, twice · www/uploads/cat.png",
		gives("204\n404"), [] {
		Sandbox			box;

		box.file("www/uploads/cat.png", "png");
		Site			site(defaultConfig());
		HttpRequest		req = request("DELETE /upload/cat.png");
		RouteResult		route = site.route(RouteAction::DeleteResource, req, "/upload/");
		int				first = buildResponse(req, route).statusCode;
		int				second = buildResponse(req, route).statusCode;

		return (std::to_string(first) + "\n" + std::to_string(second));
	});

	/* ------------------------------------------------ the cards */

	responds(t, "t9 · an upload is stored: 201 with Location",
		upload(cat),
		{"status = 201", "wire = HTTP/1.1 201 Created", "header Location = /upload/cat.png",
		 "disk www/uploads/cat.png = file, 3 bytes", "content www/uploads/cat.png = png"});
	/* only the last path part is kept: an ordinary upload called index.html, in www/uploads */
	responds(t, "t10 · an upload's file name loses its folders",
		upload(multipart({filePart("../../www/html/index.html", "png")})),
		{"status = 201", "header Location = /upload/index.html",
		 "disk www/uploads/index.html = file, 3 bytes", "content www/html/index.html = <h1>webserv</h1>\\n"});
	responds(t, "t11 · the name is taken: 409, and the old file stays as it was",
		upload(cat).file("www/uploads/cat.png", "older"),
		{"status = 409", "reason = Conflict", "content www/uploads/cat.png = older"});
	responds(t, "the name is taken by a folder: 409, and it stays",
		upload(cat).dir("www/uploads/cat.png"),
		{"status = 409", "disk www/uploads/cat.png = folder"});

	/* ------------------------------------------------ the bytes */

	/* cut at "--XyZ" instead of "\r\n--XyZ", and the file ends in two bytes too many */
	responds(t, "the \\r\\n before the delimiter isn't the file's",
		upload(multipart({filePart("cat.txt", "meow\n")})),
		{"status = 201", "content www/uploads/cat.txt = meow\\n"});
	/* captured with nc -l from curl 7.81: curl -F "file=@cat.txt" localhost:8099/upload/ */
	responds(t, "the bytes curl -F sends: its boundary, its headers, meow\\n",
		posted("--------------------------74b53a15301f8b8e\r\n"
			"Content-Disposition: form-data; name=\"file\"; filename=\"cat.txt\"\r\n"
			"Content-Type: text/plain\r\n"
			"\r\n"
			"meow\n"
			"\r\n--------------------------74b53a15301f8b8e--\r\n")
			.header("Content-Type", "multipart/form-data; boundary=------------------------74b53a15301f8b8e"),
		{"status = 201", "header Location = /upload/cat.txt", "content www/uploads/cat.txt = meow\\n"});
	responds(t, "every byte value, NUL included, in order",
		upload(multipart({filePart("bytes.bin", everyByte())})),
		{"status = 201", "disk www/uploads/bytes.bin = file, 256 bytes",
		 "content www/uploads/bytes.bin = " + oneLine(everyByte())});
	/* only "\r\n--XyZ" ends the file: a search for "--XyZ" stops at the x */
	responds(t, "--XyZ inside a line of the file doesn't end it",
		upload(multipart({filePart("notes.txt", "x--XyZ y")})),
		{"status = 201", "content www/uploads/notes.txt = x--XyZ y"});
	/* a split at "\r\n--" or at the first "\r\n\r\n" after the headers' own cuts the file short */
	responds(t, "\\r\\n--, \\r\\n\\r\\n and -- inside the file don't end it",
		upload(multipart({filePart("notes.txt", "a\r\n--b\r\n\r\nc--")})),
		{"status = 201", "content www/uploads/notes.txt = a\\r\\n--b\\r\\n\\r\\nc--"});
	responds(t, "an empty file: 201, and a file of 0 bytes",
		upload(multipart({filePart("empty.txt", "")})),
		{"status = 201", "disk www/uploads/empty.txt = file, 0 bytes"});
	t.test("1 MiB that never repeats: every byte in its place", "POST /upload/ · big.bin, 1 MiB, patterned",
		gives("201\nthe same 1048576 bytes"), [] {
		Sandbox				box;

		box.dir("www/uploads");
		Site				site(defaultConfig());
		const std::string	bytes = patterned(1 << 20);
		HttpRequest			req = uploadRequest(multipart({filePart("big.bin", bytes)}));
		HttpResponse		response = buildResponse(req, site.route(RouteAction::Upload, req, "/upload/"));
		std::string			got = std::to_string(response.statusCode) + "\n";

		if (box.kind("www/uploads/big.bin").compare(0, 5, "file,") != 0)
			return (got + "www/uploads/big.bin: " + box.kind("www/uploads/big.bin"));
		if (box.read("www/uploads/big.bin") != bytes)
			return (got + "different bytes: " + box.kind("www/uploads/big.bin"));
		return (got + "the same 1048576 bytes");
	});

	/* ------------------------------------------------ the boundary */

	responds(t, "the boundary in quotes",
		posted(cat).header("Content-Type", "multipart/form-data; boundary=\"XyZ\""),
		{"status = 201", "content www/uploads/cat.png = png"});
	responds(t, "another parameter after the boundary",
		posted(cat).header("Content-Type", "multipart/form-data; boundary=XyZ; charset=utf-8"),
		{"status = 201", "content www/uploads/cat.png = png"});
	responds(t, "no space after the ';'",
		posted(cat).header("Content-Type", "multipart/form-data;boundary=XyZ"),
		{"status = 201", "content www/uploads/cat.png = png"});
	/* RFC 9110 §8.3.1: the type and subtype are case-insensitive */
	responds(t, "the media type in another case",
		posted(cat).header("Content-Type", "Multipart/Form-Data; boundary=XyZ"),
		{"status = 201", "content www/uploads/cat.png = png"});

	/* ------------------------------------------------ the file name */

	responds(t, "a Windows path keeps only its last part",
		upload(multipart({filePart("C:\\Users\\me\\cat.png", "png")})),
		{"status = 201", "header Location = /upload/cat.png", "disk www/uploads/cat.png = file, 3 bytes"});
	for (const char *name : {"", ".", "..", "../", "a/..", "dir/"})
		responds(t, std::string("filename=\"") + name + "\": 400",
			upload(multipart({filePart(name, "png")})),
			{"status = 400"});
	responds(t, "a control byte in the name: 400",
		upload(multipart({filePart("cat\x01.png", "png")})),
		{"status = 400", "disk www/uploads/cat\x01.png = missing"});
	/* a form sent with no file chosen: the browser sends filename="" and no bytes */
	responds(t, "a browser form with no file chosen: 400",
		upload(multipart({fieldPart("note", "hi"), filePart("", "")})),
		{"status = 400"});

	/* ------------------------------------------------ which part */

	responds(t, "a field before the file: the file is stored, the field isn't",
		upload(multipart({fieldPart("note", "hi"), filePart("cat.png", "png")})),
		{"status = 201", "content www/uploads/cat.png = png", "disk www/uploads/note = missing"});
	responds(t, "two files: the first is stored, the second ignored",
		upload(multipart({filePart("cat.png", "png"), filePart("dog.png", "woof")})),
		{"status = 201", "header Location = /upload/cat.png",
		 "content www/uploads/cat.png = png", "disk www/uploads/dog.png = missing"});
	/* curl -F "upload=@cat.png": the field's name is the client's choice */
	responds(t, "any field name: the filename is what counts",
		upload(multipart({filePart("cat.png", "png", "upload")})),
		{"status = 201", "content www/uploads/cat.png = png"});
	responds(t, "fields only, no file: 400",
		upload(multipart({fieldPart("note", "hi")})),
		{"status = 400"});

	/* ------------------------------------------------ refused */

	responds(t, "no Content-Type: 415 Unsupported Media Type",
		posted(cat),
		{"status = 415", "reason = Unsupported Media Type", "wire = HTTP/1.1 415 Unsupported Media Type"});
	/* curl --data-binary @cat.png: the bytes alone, no name to save them under */
	responds(t, "a raw body, application/octet-stream: 415",
		posted("png").header("Content-Type", "application/octet-stream"),
		{"status = 415"});
	/* an HTML form without enctype="multipart/form-data" */
	responds(t, "application/x-www-form-urlencoded: 415",
		posted("file=cat.png").header("Content-Type", "application/x-www-form-urlencoded"),
		{"status = 415"});
	responds(t, "multipart, but not form-data: 415",
		posted(cat).header("Content-Type", "multipart/mixed; boundary=XyZ"),
		{"status = 415"});
	/* a 400 goes through buildErrorResponse, which adds Connection: close (step 7) */
	responds(t, "multipart/form-data without a boundary: 400, Connection: close",
		posted(cat).header("Content-Type", "multipart/form-data"),
		{"status = 400", "header Connection = close", "disk www/uploads/cat.png = missing"});
	responds(t, "an empty boundary: 400",
		posted(cat).header("Content-Type", "multipart/form-data; boundary="),
		{"status = 400", "disk www/uploads/cat.png = missing"});
	responds(t, "a boundary the body doesn't use: 400",
		upload(cat, "AbC"),
		{"status = 400", "disk www/uploads/cat.png = missing"});
	responds(t, "an empty body: 400",
		upload(""),
		{"status = 400"});
	/* the client stopped sending: half a file is not a file */
	responds(t, "no closing delimiter: 400, and nothing saved",
		upload("--XyZ\r\n" + filePart("cat.png", "png")),
		{"status = 400", "disk www/uploads/cat.png = missing"});
	responds(t, "a part whose headers never end: 400",
		upload("--XyZ\r\nContent-Disposition: form-data; name=\"file\"; filename=\"cat.png\"\r\n"),
		{"status = 400", "disk www/uploads/cat.png = missing"});

	/* ------------------------------------------------ where it goes */

	responds(t, "into upload_store, not the location's root",
		upload(cat)
			.config(uploadConfig("root ./www/html; methods POST; upload_store ./www/store;"))
			.dir("www/store"),
		{"status = 201", "content www/store/cat.png = png", "disk www/html/cat.png = missing"});
	/* what filesystemPath means for an Upload is still open with Paola: the handler doesn't read it */
	responds(t, "into upload_store, whatever filesystemPath says",
		upload(cat).filesystemPath("./www/html"),
		{"status = 201", "content www/uploads/cat.png = png", "disk www/html/cat.png = missing"});
	responds(t, "no upload_store: 403, uploads are refused here",
		upload(cat).config(uploadConfig("root ./www/uploads; methods GET POST;")),
		{"status = 403", "disk www/uploads/cat.png = missing"});
	/* today's 500 (the stub throws) passes these two by accident */
	responds(t, "the upload_store folder is missing: 500",
		Scene("POST /upload/").header("Content-Type", "multipart/form-data; boundary=XyZ").body(cat)
			.route(RouteAction::Upload, "/upload/"),
		{"status = 500", "disk www/uploads = missing"});
	if (Sandbox::asRoot())
		t.known("running as root: the folder's mode doesn't stop root, so this can't fail for the right reason");
	responds(t, "an upload_store the server may not write to: 500",
		upload(cat).dir("www/uploads", 0555),
		{"status = 500", "disk www/uploads/cat.png = missing"});

	/* ------------------------------------------------ the answer */

	responds(t, "201's page: short HTML",
		upload(cat),
		{"status = 201", "header Content-Type = text/html", "body has 201 Created = yes"});
	/* the Location is a URL: percentEncode, as the listing's links (step 5) */
	responds(t, "a space in the name: stored as it is, encoded in Location",
		upload(multipart({filePart("my cat.png", "png")})),
		{"status = 201", "header Location = /upload/my%20cat.png", "content www/uploads/my cat.png = png"});
	responds(t, "a % in the name: %25 in Location",
		upload(multipart({filePart("100%.txt", "png")})),
		{"status = 201", "header Location = /upload/100%25.txt", "disk www/uploads/100%.txt = file, 3 bytes"});

	/* ------------------------------------------------ the done check */

	/* handover §6: the upload's Location is where DELETE finds it, once */
	t.test("upload, then DELETE at its Location: 201, 204, then 404",
		"POST /upload/ cat.png · DELETE <its Location> · the same DELETE again",
		gives("201 Location: /upload/cat.png\n204\n404"), [cat] {
		Sandbox			box;

		box.dir("www/uploads");
		Site			site(defaultConfig());
		HttpRequest		post = uploadRequest(cat);
		HttpResponse	created = buildResponse(post, site.route(RouteAction::Upload, post, "/upload/"));
		std::string		got = std::to_string(created.statusCode) + " Location: "
							+ (created.hasHeader("Location") ? created.getHeader("Location") : "(none)");

		if (!created.hasHeader("Location"))
			return (got);
		HttpRequest		del = request("DELETE " + created.getHeader("Location"));
		RouteResult		route = site.route(RouteAction::DeleteResource, del, "/upload/");

		got += "\n" + std::to_string(buildResponse(del, route).statusCode);
		got += "\n" + std::to_string(buildResponse(del, route).statusCode);
		return (got);
	});

	/* ------------------------------------------------ file descriptors */

	/* the count right around the whole scene: the sandbox and the site open nothing they keep */
	auto	noFdLeft = [&t](const std::string &name, const Scene &scene) {
		t.test(name, scene.describe(), gives("as many open fds after buildResponse as before"), [&scene] {
			int	before = openFds();

			scene.check({});
			int	after = openFds();

			if (before < 0)
				return (std::string("can't list /dev/fd"));
			if (after != before)
				return (std::to_string(after - before) + " more open after buildResponse than before");
			return (std::string("as many open fds after buildResponse as before"));
		});
	};

	noFdLeft("no fd left open after a stored upload", upload(cat));
	noFdLeft("no fd left open after a 409", upload(cat).file("www/uploads/cat.png", "older"));
	noFdLeft("no fd left open after a 400", upload("--XyZ\r\n" + filePart("cat.png", "png")));
	noFdLeft("no fd left open after a 500", upload(cat).dir("www/uploads", 0555));
	noFdLeft("no fd left open after a DELETE",
		Scene("DELETE /upload/cat.png").route(RouteAction::DeleteResource, "/upload/")
			.file("www/uploads/cat.png", "png"));
}
