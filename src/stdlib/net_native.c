// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-25
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.
// --------------------------------------------------
//
// Real networking: blocking TCP sockets (POSIX / Winsock) plus a
// small HTTP/1.1 client. This replaces the previous mock that
// simulated listeners/connections with a counter and returned a
// canned request string from read().
//
// Handles are ObjForeign values: `library` holds the socket
// descriptor, `name` is the role tag ("TCPListener"/"TCPSocket"),
// and `finalizer` closes the descriptor when GC collects the
// handle. Explicit close() nulls both fields first, so a closed
// descriptor can never be double-closed (which could hit an
// unrelated socket reused by the OS in the meantime).
//
// All operations are blocking, like Python's default socket mode.
// URL support is plain http:// only (no TLS); https:// URLs make
// http_get/http_post return null.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../include/common.h"
#include "../../include/vm.h"
#include "../../include/value.h"
#include "../../include/object.h"

#ifdef _WIN32
#  include <winsock2.h>
#  include <ws2tcpip.h>
typedef SOCKET prox_sock_t;
#  define PROX_INVALID_SOCKET INVALID_SOCKET
#  define PROX_CLOSE_SOCK(s) closesocket(s)
static int proxNetInit(void) {
    static int initialized = 0;
    if (!initialized) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return -1;
        initialized = 1;
    }
    return 0;
}
#else
#  include <sys/socket.h>
#  include <sys/types.h>
#  include <netinet/in.h>
#  include <arpa/inet.h>
#  include <netdb.h>
#  include <unistd.h>
#  include <signal.h>
typedef int prox_sock_t;
#  define PROX_INVALID_SOCKET (-1)
#  define PROX_CLOSE_SOCK(s) close(s)
#  ifndef MSG_NOSIGNAL
#    define MSG_NOSIGNAL 0
#  endif
static int proxNetInit(void) {
    // Writing to a closed socket must fail with EPIPE, not kill
    // the process with SIGPIPE.
    signal(SIGPIPE, SIG_IGN);
    return 0;
}
#endif

extern VM vm;

// ----------------------------------------------------------------------------
// Helpers
// ----------------------------------------------------------------------------

static void proxSocketFinalizer(void* library) {
    if (library != NULL) PROX_CLOSE_SOCK((prox_sock_t)(intptr_t)library);
}

static prox_sock_t proxSockOf(Value v) {
    if (!IS_FOREIGN(v)) return PROX_INVALID_SOCKET;
    ObjForeign* foreign = AS_FOREIGN(v);
    if (foreign->library == NULL) return PROX_INVALID_SOCKET;
    return (prox_sock_t)(intptr_t)foreign->library;
}

static Value makeSocketHandle(prox_sock_t fd, const char* tag) {
    ObjString* tagObj = copyString(tag, (int)strlen(tag));
    push(&vm, OBJ_VAL(tagObj));
    ObjForeign* foreign = newForeign(tagObj, (void*)(intptr_t)fd, NULL, proxSocketFinalizer);
    pop(&vm);
    return OBJ_VAL(foreign);
}

static prox_sock_t proxConnect(const char* host, int port) {
    char portStr[16];
    snprintf(portStr, sizeof(portStr), "%d", port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = NULL;
    if (getaddrinfo(host, portStr, &hints, &res) != 0) return PROX_INVALID_SOCKET;
    prox_sock_t fd = PROX_INVALID_SOCKET;
    for (struct addrinfo* rp = res; rp != NULL; rp = rp->ai_next) {
        fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (fd == PROX_INVALID_SOCKET) continue;
        if (connect(fd, rp->ai_addr, rp->ai_addrlen) == 0) break;
        PROX_CLOSE_SOCK(fd);
        fd = PROX_INVALID_SOCKET;
    }
    freeaddrinfo(res);
    return fd;
}

static prox_sock_t proxListen(const char* host, int port) {
    char portStr[16];
    snprintf(portStr, sizeof(portStr), "%d", port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    struct addrinfo* res = NULL;
    if (getaddrinfo(host, portStr, &hints, &res) != 0) return PROX_INVALID_SOCKET;
    prox_sock_t fd = PROX_INVALID_SOCKET;
    for (struct addrinfo* rp = res; rp != NULL; rp = rp->ai_next) {
        fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (fd == PROX_INVALID_SOCKET) continue;
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof(one));
        if (bind(fd, rp->ai_addr, rp->ai_addrlen) == 0 && listen(fd, 16) == 0) break;
        PROX_CLOSE_SOCK(fd);
        fd = PROX_INVALID_SOCKET;
    }
    freeaddrinfo(res);
    return fd;
}

static int proxSendAll(prox_sock_t fd, const char* buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
#ifdef _WIN32
        int n = send(fd, buf + sent, (int)(len - sent), 0);
#else
        ssize_t n = send(fd, buf + sent, len - sent, MSG_NOSIGNAL);
#endif
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

// Returns >0 bytes read, 0 on orderly EOF, -1 on error.
static int proxRecv(prox_sock_t fd, char* buf, size_t cap) {
#ifdef _WIN32
    return recv(fd, buf, (int)cap, 0);
#else
    return (int)recv(fd, buf, cap, 0);
#endif
}

// Case-insensitive substring search over a bounded range.
// Returns offset of first match or -1.
static long proxFindCI(const char* hay, size_t hayLen, const char* needle) {
    size_t needleLen = strlen(needle);
    if (needleLen == 0 || hayLen < needleLen) return -1;
    for (size_t i = 0; i + needleLen <= hayLen; i++) {
        size_t j = 0;
        while (j < needleLen) {
            char a = hay[i + j];
            char b = needle[j];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b) break;
            j++;
        }
        if (j == needleLen) return (long)i;
    }
    return -1;
}

// Decode an HTTP chunked body in place style: returns a malloc'd
// buffer (caller frees) and its length via outLen, or NULL.
static char* proxDechunk(const char* data, size_t len, size_t* outLen) {
    char* out = (char*)malloc(len + 1);
    if (!out) return NULL;
    size_t outPos = 0;
    size_t pos = 0;
    while (pos < len) {
        // chunk-size line (hex, optional extensions after ';')
        unsigned long chunkSize = 0;
        bool anyDigit = false;
        while (pos < len && data[pos] != '\r' && data[pos] != '\n') {
            char c = data[pos];
            unsigned digit;
            if (c >= '0' && c <= '9') digit = (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') digit = (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') digit = (unsigned)(c - 'A' + 10);
            else if (c == ';') {
                while (pos < len && data[pos] != '\r' && data[pos] != '\n') pos++;
                break;
            } else {
                free(out);
                return NULL;
            }
            chunkSize = (chunkSize << 4) | digit;
            anyDigit = true;
            pos++;
        }
        if (!anyDigit) { free(out); return NULL; }
        // skip CRLF
        while (pos < len && (data[pos] == '\r' || data[pos] == '\n')) pos++;
        if (chunkSize == 0) break;
        if (pos + chunkSize > len || outPos + chunkSize > len) { free(out); return NULL; }
        memcpy(out + outPos, data + pos, chunkSize);
        outPos += chunkSize;
        pos += chunkSize;
        while (pos < len && (data[pos] == '\r' || data[pos] == '\n')) pos++;
    }
    out[outPos] = '\0';
    *outLen = outPos;
    return out;
}

// ----------------------------------------------------------------------------
// Socket natives
// ----------------------------------------------------------------------------

// net.tcp_listener(host, port) -> Listener handle (or null)
static Value native_tcp_listener(int argCount, Value* args) {
    if (argCount < 2 || !IS_STRING(args[0]) || !IS_NUMBER(args[1])) return NIL_VAL;
    if (proxNetInit() != 0) return NIL_VAL;
    prox_sock_t fd = proxListen(AS_CSTRING(args[0]), (int)AS_NUMBER(args[1]));
    if (fd == PROX_INVALID_SOCKET) return NIL_VAL;
    return makeSocketHandle(fd, "TCPListener");
}

// net.listener_port(listener) -> bound port number (or null)
static Value native_listener_port(int argCount, Value* args) {
    if (argCount < 1) return NIL_VAL;
    prox_sock_t fd = proxSockOf(args[0]);
    if (fd == PROX_INVALID_SOCKET) return NIL_VAL;
    struct sockaddr_storage addr;
    socklen_t addrLen = sizeof(addr);
    if (getsockname(fd, (struct sockaddr*)&addr, &addrLen) != 0) return NIL_VAL;
    if (addr.ss_family == AF_INET) {
        return NUMBER_VAL((double)ntohs(((struct sockaddr_in*)&addr)->sin_port));
    }
    if (addr.ss_family == AF_INET6) {
        return NUMBER_VAL((double)ntohs(((struct sockaddr_in6*)&addr)->sin6_port));
    }
    return NIL_VAL;
}

// net.accept(listener) -> Socket handle (blocking; or null)
static Value native_accept(int argCount, Value* args) {
    if (argCount < 1) return NIL_VAL;
    prox_sock_t listener = proxSockOf(args[0]);
    if (listener == PROX_INVALID_SOCKET) return NIL_VAL;
    prox_sock_t fd;
#ifdef _WIN32
    fd = accept(listener, NULL, NULL);
#else
    fd = accept(listener, NULL, NULL);
#endif
    if (fd == PROX_INVALID_SOCKET) return NIL_VAL;
    return makeSocketHandle(fd, "TCPSocket");
}

// net.connect(host, port) -> Socket handle (or null)
static Value native_connect(int argCount, Value* args) {
    if (argCount < 2 || !IS_STRING(args[0]) || !IS_NUMBER(args[1])) return NIL_VAL;
    if (proxNetInit() != 0) return NIL_VAL;
    prox_sock_t fd = proxConnect(AS_CSTRING(args[0]), (int)AS_NUMBER(args[1]));
    if (fd == PROX_INVALID_SOCKET) return NIL_VAL;
    return makeSocketHandle(fd, "TCPSocket");
}

// net.read(socket) -> String (one recv, up to 64KiB; "" on EOF; null on error)
static Value native_read(int argCount, Value* args) {
    if (argCount < 1) return NIL_VAL;
    prox_sock_t fd = proxSockOf(args[0]);
    if (fd == PROX_INVALID_SOCKET) return NIL_VAL;
    char* buf = (char*)malloc(65536);
    if (!buf) return NIL_VAL;
    int n = proxRecv(fd, buf, 65536);
    if (n < 0) { free(buf); return NIL_VAL; }
    Value result = OBJ_VAL(copyString(buf, n));
    free(buf);
    return result;
}

// net.write(socket, data) -> bytes written (or null)
static Value native_write(int argCount, Value* args) {
    if (argCount < 2 || !IS_STRING(args[1])) return NIL_VAL;
    prox_sock_t fd = proxSockOf(args[0]);
    if (fd == PROX_INVALID_SOCKET) return NIL_VAL;
    ObjString* data = AS_STRING(args[1]);
    if (proxSendAll(fd, data->chars, (size_t)data->length) != 0) return NIL_VAL;
    return NUMBER_VAL((double)data->length);
}

// net.close(handle) -> true (idempotent; GC finalizer made inert)
static Value native_close(int argCount, Value* args) {
    if (argCount < 1 || !IS_FOREIGN(args[0])) return NIL_VAL;
    ObjForeign* foreign = AS_FOREIGN(args[0]);
    if (foreign->library != NULL) {
        PROX_CLOSE_SOCK((prox_sock_t)(intptr_t)foreign->library);
        foreign->library = NULL;
        foreign->finalizer = NULL;
    }
    return BOOL_VAL(true);
}

// ----------------------------------------------------------------------------
// HTTP client (http:// only)
// ----------------------------------------------------------------------------

#define PROX_HTTP_MAX_RESPONSE (16 * 1024 * 1024)

// Parse http://host[:port][/path]. Returns false for https://,
// empty host, or malformed input. pathOut borrows into url.
static bool proxParseHttpUrl(const char* url, char* hostBuf, size_t hostCap,
                             int* portOut, const char** pathOut) {
    if (strncmp(url, "http://", 7) != 0) return false;
    const char* p = url + 7;
    const char* slash = strchr(p, '/');
    const char* hostEnd = slash ? slash : p + strlen(p);
    const char* colon = NULL;
    for (const char* q = p; q < hostEnd; q++) {
        if (*q == ':') colon = q;
    }
    const char* nameEnd = colon ? colon : hostEnd;
    size_t hlen = (size_t)(nameEnd - p);
    if (hlen == 0 || hlen >= hostCap) return false;
    memcpy(hostBuf, p, hlen);
    hostBuf[hlen] = '\0';
    *portOut = 80;
    if (colon) {
        *portOut = atoi(colon + 1);
        if (*portOut <= 0 || *portOut > 65535) return false;
    }
    *pathOut = slash ? slash : "/";
    return true;
}

static Value proxHttpExchange(const char* method, const char* url, const char* body) {
    char host[256];
    int port = 80;
    const char* path = "/";
    if (!proxParseHttpUrl(url, host, sizeof(host), &port, &path)) return NIL_VAL;
    if (proxNetInit() != 0) return NIL_VAL;
    prox_sock_t fd = proxConnect(host, port);
    if (fd == PROX_INVALID_SOCKET) return NIL_VAL;

    // Request headers.
    char reqHead[1024];
    if (body != NULL) {
        snprintf(reqHead, sizeof(reqHead),
                 "%s %s HTTP/1.1\r\nHost: %s:%d\r\nConnection: close\r\n"
                 "Content-Type: text/plain; charset=utf-8\r\nContent-Length: %d\r\n\r\n",
                 method, path, host, port, (int)strlen(body));
    } else {
        snprintf(reqHead, sizeof(reqHead),
                 "%s %s HTTP/1.1\r\nHost: %s:%d\r\nConnection: close\r\n"
                 "Accept: */*\r\n\r\n",
                 method, path, host, port);
    }
    if (proxSendAll(fd, reqHead, strlen(reqHead)) != 0 ||
        (body != NULL && proxSendAll(fd, body, strlen(body)) != 0)) {
        PROX_CLOSE_SOCK(fd);
        return NIL_VAL;
    }

    // Read whole response (server sees Connection: close).
    size_t cap = 8192;
    size_t len = 0;
    char* resp = (char*)malloc(cap);
    if (!resp) { PROX_CLOSE_SOCK(fd); return NIL_VAL; }
    bool failed = false;
    for (;;) {
        if (len == cap) {
            if (cap >= PROX_HTTP_MAX_RESPONSE) { failed = true; break; }
            size_t newCap = cap * 2;
            if (newCap > PROX_HTTP_MAX_RESPONSE) newCap = PROX_HTTP_MAX_RESPONSE;
            char* grown = (char*)realloc(resp, newCap);
            if (!grown) { failed = true; break; }
            resp = grown;
            cap = newCap;
        }
        int n = proxRecv(fd, resp + len, cap - len);
        if (n < 0) { failed = true; break; }
        if (n == 0) break;
        len += (size_t)n;
    }
    PROX_CLOSE_SOCK(fd);
    if (failed) { free(resp); return NIL_VAL; }

    // Status from the first line ("HTTP/1.1 200 OK").
    int status = 0;
    {
        const char* sp = (const char*)memchr(resp, ' ', len);
        if (sp != NULL) status = atoi(sp + 1);
    }

    // Body after the header terminator.
    const char* bodyPtr = resp;
    size_t bodyLen = len;
    size_t headerLen = 0;
    for (size_t i = 0; i + 3 < len; i++) {
        if (resp[i] == '\r' && resp[i + 1] == '\n' && resp[i + 2] == '\r' && resp[i + 3] == '\n') {
            headerLen = i + 4;
            break;
        }
    }
    if (headerLen > 0) {
        bodyPtr = resp + headerLen;
        bodyLen = len - headerLen;
        long te = proxFindCI(resp, headerLen, "transfer-encoding:");
        if (te >= 0 && proxFindCI(resp + te, headerLen - (size_t)te, "chunked") >= 0) {
            size_t decodedLen = 0;
            char* decoded = proxDechunk(bodyPtr, bodyLen, &decodedLen);
            if (decoded == NULL) { free(resp); return NIL_VAL; }
            free(resp);
            resp = decoded;
            bodyPtr = resp;
            bodyLen = decodedLen;
        }
    }

    ObjDictionary* dict = newDictionary();
    push(&vm, OBJ_VAL(dict));
    ObjString* statusKey = copyString("status", 6);
    push(&vm, OBJ_VAL(statusKey));
    tableSet(&dict->items, statusKey, NUMBER_VAL((double)status));
    pop(&vm);
    ObjString* bodyKey = copyString("body", 4);
    push(&vm, OBJ_VAL(bodyKey));
    ObjString* bodyVal = copyString(bodyPtr, (int)bodyLen);
    push(&vm, OBJ_VAL(bodyVal));
    tableSet(&dict->items, bodyKey, OBJ_VAL(bodyVal));
    pop(&vm);
    pop(&vm);
    Value result = pop(&vm);
    free(resp);
    return result;
}

// net.http_get(url) -> {status, body} (or null)
static Value native_http_get(int argCount, Value* args) {
    if (argCount < 1 || !IS_STRING(args[0])) return NIL_VAL;
    return proxHttpExchange("GET", AS_CSTRING(args[0]), NULL);
}

// net.http_post(url, body) -> {status, body} (or null)
static Value native_http_post(int argCount, Value* args) {
    if (argCount < 2 || !IS_STRING(args[0]) || !IS_STRING(args[1])) return NIL_VAL;
    return proxHttpExchange("POST", AS_CSTRING(args[0]), AS_CSTRING(args[1]));
}

// ----------------------------------------------------------------------------
// Module registration
// ----------------------------------------------------------------------------

static void defineModuleFn(ObjModule* module, const char* name, NativeFn function) {
    ObjString* nameObj = copyString(name, (int)strlen(name));
    push(&vm, OBJ_VAL(nameObj));
    push(&vm, OBJ_VAL(newNative(function)));
    tableSet(&module->exports, nameObj, peek(&vm, 0));
    pop(&vm);
    pop(&vm);
}

ObjModule* create_std_net_module(void) {
    ObjString* name = copyString("std.native.net", 14);
    push(&vm, OBJ_VAL(name));
    ObjModule* module = newModule(name);
    push(&vm, OBJ_VAL(module));

    defineModuleFn(module, "tcp_listener", native_tcp_listener);
    defineModuleFn(module, "listener_port", native_listener_port);
    defineModuleFn(module, "accept", native_accept);
    defineModuleFn(module, "connect", native_connect);
    defineModuleFn(module, "read", native_read);
    defineModuleFn(module, "write", native_write);
    defineModuleFn(module, "close", native_close);
    defineModuleFn(module, "http_get", native_http_get);
    defineModuleFn(module, "http_post", native_http_post);

    pop(&vm);
    pop(&vm);
    return module;
}
