#include "http.h"
#include <stdio.h>
#include <string.h>

#ifdef HAVE_CURL
#include <switch.h>
#include <curl/curl.h>
#include <sys/stat.h>

#define CA_PATH "sdmc:/switch/restore_saves/cacert.pem"

static bool g_ready = false;

bool http_available(void) { return true; }

void http_init(void)
{
    if (g_ready) return;
    nifmInitialize(NifmServiceType_User);
    socketInitializeDefault();
    curl_global_init(CURL_GLOBAL_DEFAULT);
    g_ready = true;
}

void http_exit(void)
{
    if (!g_ready) return;
    curl_global_cleanup();
    socketExit();
    nifmExit();
    g_ready = false;
}

typedef struct { char* b; size_t cap, len; bool truncated; } Buf;

static size_t on_data(char* p, size_t sz, size_t n, void* ud)
{
    Buf* b = ud;
    size_t k = sz * n;
    size_t room = b->cap > b->len + 1 ? b->cap - b->len - 1 : 0;
    size_t c = k < room ? k : room;
    if (c < k) b->truncated = true;
    memcpy(b->b + b->len, p, c);
    b->len += c;
    b->b[b->len] = 0;
    return k;
}

int http_get(const char* url, char* body, size_t cap, long* status, char* err, size_t nerr)
{
    CURL* c = curl_easy_init();
    if (!c) { snprintf(err, nerr, "curl_easy_init falhou"); return -1; }
    Buf b = { body, cap, 0, false };
    if (cap) body[0] = 0;
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 3L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 12L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "restore_saves/1.4");
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_data);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &b);
    struct stat st;
    if (stat(CA_PATH, &st) == 0) {
        curl_easy_setopt(c, CURLOPT_CAINFO, CA_PATH);          // com cacert.pem: verifica o certificado
    } else {
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);       // sem ele nao ha como verificar; so nomes de jogos transitam
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
    }
    CURLcode rc = curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(c);
    if (rc != CURLE_OK) { snprintf(err, nerr, "%s", curl_easy_strerror(rc)); return -1; }
    if (b.truncated) { snprintf(err, nerr, "resposta maior que o buffer (%u bytes)", (unsigned)cap); return -1; }
    *status = code;
    return 0;
}

#else   // build sem libcurl

bool http_available(void) { return false; }
void http_init(void) {}
void http_exit(void) {}
int  http_get(const char* url, char* body, size_t cap, long* status, char* err, size_t nerr)
{
    (void)url; (void)body; (void)cap; (void)status;
    snprintf(err, nerr, "build sem suporte a rede");
    return -1;
}
#endif
