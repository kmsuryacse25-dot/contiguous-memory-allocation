/*
 * Optional Option B: Lightweight Pure-C HTTP Server
 * Serves ./frontend (index.html, style.css, script.js) and handles POST /api/simulate
 * by invoking the compiled C simulator (memory_alloc.exe / ./memory_alloc).
 *
 * Compile on Windows: gcc -Wall -Wextra -std=c11 server.c -o server.exe -lws2_32
 * Compile on Linux:   gcc -Wall -Wextra -std=c11 server.c -o server
 */

#ifdef _WIN32
  #define _CRT_SECURE_NO_WARNINGS
  #include <process.h>
  #include <winsock2.h>
  #include <ws2tcpip.h>
  typedef SOCKET sock_t;
  #define CLOSE_SOCK(s) closesocket(s)
  #define INVALID_SOCK INVALID_SOCKET
  #define SIM_BIN "memory_alloc.exe"
#else
  #include <arpa/inet.h>
  #include <netinet/in.h>
  #include <sys/socket.h>
  #include <unistd.h>
  typedef int sock_t;
  #define CLOSE_SOCK(s) close(s)
  #define INVALID_SOCK (-1)
  #define SIM_BIN "./memory_alloc"
#endif

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PORT 5000
#define REQ_BUF_SIZE 65536
#define MAX_ITEMS 25

/* Read an entire file into a heap-allocated buffer; caller frees */
static char *readFileAlloc(const char *path, size_t *outLen) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;

    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    if (sz < 0) {
        fclose(fp);
        return NULL;
    }
    rewind(fp);

    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(fp);
        return NULL;
    }
    size_t n = fread(buf, 1, (size_t)sz, fp);
    buf[n] = '\0';
    fclose(fp);
    if (outLen) *outLen = n;
    return buf;
}

/* Send complete buffer over TCP socket */
static void sendAll(sock_t client, const char *data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        int chunk = send(client, data + sent, (int)(len - sent), 0);
        if (chunk <= 0) break;
        sent += (size_t)chunk;
    }
}

/* Send an HTTP response with status, content-type, and body */
static void sendHttpResponse(sock_t client, const char *status,
                             const char *contentType, const char *body, size_t bodyLen) {
    char header[512];
    int headerLen = snprintf(
        header, sizeof(header),
        "HTTP/1.1 %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n"
        "Access-Control-Allow-Origin: *\r\n\r\n",
        status, contentType, bodyLen
    );
    if (headerLen > 0) {
        sendAll(client, header, (size_t)headerLen);
        if (body && bodyLen > 0) {
            sendAll(client, body, bodyLen);
        }
    }
}

static void sendJsonError(sock_t client, const char *status, const char *msg) {
    char body[256];
    int len = snprintf(body, sizeof(body), "{\"error\":\"%s\"}", msg);
    if (len > 0) {
        sendHttpResponse(client, status, "application/json", body, (size_t)len);
    }
}

/* Parse a JSON integer array for a given key, e.g. "blocks":[100,500,...] */
static int parseJsonIntArray(const char *json, const char *key, int out[], int maxCount) {
    char pattern[64];
    snprintf(pattern, sizeof(pattern), "\"%s\"", key);

    const char *p = strstr(json, pattern);
    if (!p) return -1;
    p += strlen(pattern);

    while (*p && *p != '[') p++;
    if (*p != '[') return -1;
    p++;

    int count = 0;
    while (*p && *p != ']') {
        while (*p && (isspace((unsigned char)*p) || *p == ',')) p++;
        if (*p == ']') break;
        if (!isdigit((unsigned char)*p)) return -1;

        char *endPtr = NULL;
        long val = strtol(p, &endPtr, 10);
        if (endPtr == p || val <= 0 || val > 1000000) return -1;
        if (count >= maxCount) return -1;

        out[count++] = (int)val;
        p = endPtr;
    }
    return (*p == ']' && count > 0) ? count : -1;
}

/* Case-insensitive substring search for HTTP Content-Length header */
static int extractContentLength(const char *headers) {
    const char *target = "content-length:";
    size_t targetLen = strlen(target);
    const char *p = headers;
    while (*p) {
        size_t i = 0;
        while (i < targetLen && p[i] && tolower((unsigned char)p[i]) == target[i]) {
            i++;
        }
        if (i == targetLen) {
            return atoi(p + targetLen);
        }
        const char *nl = strchr(p, '\n');
        if (!nl) break;
        p = nl + 1;
    }
    return 0;
}

/* Handle POST /api/simulate by invoking the compiled C core binary */
static void handleSimulate(sock_t client, const char *body) {
    int blocks[MAX_ITEMS];
    int procs[MAX_ITEMS];

    int numBlocks = parseJsonIntArray(body, "blocks", blocks, MAX_ITEMS);
    int numProcs = parseJsonIntArray(body, "processes", procs, MAX_ITEMS);

    if (numBlocks <= 0 || numProcs <= 0) {
        sendJsonError(client, "400 Bad Request",
                      "Invalid blocks or processes (must be 1..25 positive integers).");
        return;
    }

    FILE *inFp = fopen("sim_input.tmp", "w");
    if (!inFp) {
        sendJsonError(client, "500 Internal Server Error", "Failed to create temporary input file.");
        return;
    }
    fprintf(inFp, "%d\n", numBlocks);
    for (int i = 0; i < numBlocks; i++) fprintf(inFp, "%d ", blocks[i]);
    fprintf(inFp, "\n%d\n", numProcs);
    for (int i = 0; i < numProcs; i++) fprintf(inFp, "%d ", procs[i]);
    fprintf(inFp, "\n");
    fclose(inFp);

#ifdef _WIN32
    int rc = _spawnl(_P_WAIT, SIM_BIN, SIM_BIN, "--batch", "sim_input.tmp", "trace.json", NULL);
#else
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "%s --batch sim_input.tmp trace.json", SIM_BIN);
    int rc = system(cmd);
#endif
    remove("sim_input.tmp");

    if (rc != 0) {
        sendJsonError(client, "500 Internal Server Error",
                      "C simulator failed. Ensure main.c is compiled to " SIM_BIN ".");
        return;
    }

    size_t jsonLen = 0;
    char *jsonBuf = readFileAlloc("trace.json", &jsonLen);
    if (!jsonBuf) {
        sendJsonError(client, "500 Internal Server Error", "Could not read trace.json.");
        return;
    }

    sendHttpResponse(client, "200 OK", "application/json", jsonBuf, jsonLen);
    free(jsonBuf);
}

/* Serve static frontend files or API endpoint */
static void handleClient(sock_t client) {
    char *req = (char *)malloc(REQ_BUF_SIZE + 1);
    if (!req) {
        CLOSE_SOCK(client);
        return;
    }

    int total = 0;
    char *headerEnd = NULL;
    while (total < REQ_BUF_SIZE) {
        int n = recv(client, req + total, REQ_BUF_SIZE - total, 0);
        if (n <= 0) break;
        total += n;
        req[total] = '\0';

        headerEnd = strstr(req, "\r\n\r\n");
        if (headerEnd) {
            int contentLen = extractContentLength(req);
            int headerBytes = (int)(headerEnd + 4 - req);
            if (total >= headerBytes + contentLen) break;
        }
    }

    if (total <= 0) {
        free(req);
        CLOSE_SOCK(client);
        return;
    }

    char method[16] = {0};
    char path[128] = {0};
    sscanf(req, "%15s %127s", method, path);

    if (strcmp(method, "GET") == 0) {
        const char *filePath = NULL;
        const char *mime = "text/plain";

        if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0) {
            filePath = "frontend/index.html";
            mime = "text/html; charset=utf-8";
        } else if (strcmp(path, "/style.css") == 0) {
            filePath = "frontend/style.css";
            mime = "text/css; charset=utf-8";
        } else if (strcmp(path, "/script.js") == 0) {
            filePath = "frontend/script.js";
            mime = "application/javascript; charset=utf-8";
        }

        if (filePath) {
            size_t len = 0;
            char *content = readFileAlloc(filePath, &len);
            if (content) {
                sendHttpResponse(client, "200 OK", mime, content, len);
                free(content);
            } else {
                const char *nf = "File not found";
                sendHttpResponse(client, "404 Not Found", "text/plain", nf, strlen(nf));
            }
        } else {
            const char *nf = "Not found";
            sendHttpResponse(client, "404 Not Found", "text/plain", nf, strlen(nf));
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/simulate") == 0) {
        const char *body = headerEnd ? (headerEnd + 4) : "";
        handleSimulate(client, body);
    } else if (strcmp(method, "OPTIONS") == 0) {
        sendHttpResponse(client, "204 No Content", "text/plain", "", 0);
    } else {
        const char *bad = "Method not allowed";
        sendHttpResponse(client, "405 Method Not Allowed", "text/plain", bad, strlen(bad));
    }

    free(req);
    CLOSE_SOCK(client);
}

int main(void) {
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        fprintf(stderr, "WSAStartup failed.\n");
        return 1;
    }
#endif

    sock_t serverSock = socket(AF_INET, SOCK_STREAM, 0);
    if (serverSock == INVALID_SOCK) {
        fprintf(stderr, "Failed to create socket.\n");
        return 1;
    }

    int opt = 1;
    setsockopt(serverSock, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); /* 127.0.0.1 */
    addr.sin_port = htons(PORT);

    if (bind(serverSock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        fprintf(stderr, "Failed to bind to 127.0.0.1:%d (port may already be in use).\n", PORT);
        CLOSE_SOCK(serverSock);
        return 1;
    }

    if (listen(serverSock, 10) != 0) {
        fprintf(stderr, "Listen failed.\n");
        CLOSE_SOCK(serverSock);
        return 1;
    }

    printf("Pure-C HTTP Server running at http://127.0.0.1:%d\n", PORT);
    printf("Press Ctrl+C to stop.\n");

    while (1) {
        sock_t client = accept(serverSock, NULL, NULL);
        if (client != INVALID_SOCK) {
            handleClient(client);
        }
    }

    CLOSE_SOCK(serverSock);
#ifdef _WIN32
    WSACleanup();
#endif
    return 0;
}
