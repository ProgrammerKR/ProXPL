#!/usr/bin/env python3
"""Tiny loopback HTTP fixture for tests/integration/test_net_http.prox.

Serves exactly two handlers, then exits:
  GET  -> 200, chunked Transfer-Encoding ("chunked-hello")
  POST -> 201, echoes the request body (Content-Length)

Binds an ephemeral port and prints it to stdout for the test
script wrapper to read. tests/run_all_tests.sh launches this
fixture before running test_net_http.prox and passes the
captured port as the test script's argument.
"""

from http.server import BaseHTTPRequestHandler, HTTPServer


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def do_GET(self):
        body = b"chunked-hello"
        self.send_response(200)
        self.send_header("Transfer-Encoding", "chunked")
        self.send_header("Connection", "close")
        self.end_headers()
        half = len(body) // 2
        self.wfile.write(b"%x\r\n%s\r\n" % (half, body[:half]))
        self.wfile.write(b"%x\r\n%s\r\n" % (len(body) - half, body[half:]))
        self.wfile.write(b"0\r\n\r\n")

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        data = self.rfile.read(length)
        self.send_response(201)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(data)


def main():
    server = HTTPServer(("127.0.0.1", 0), Handler)
    print(server.server_address[1], flush=True)
    server.handle_request()  # GET
    server.handle_request()  # POST


if __name__ == "__main__":
    main()
