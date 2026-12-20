// Declaracoes minimas do libcurl, so para checar a sintaxe de http.c em PC.
#pragma once
typedef void CURL;
typedef int CURLcode;
#define CURLE_OK 0
#define CURL_GLOBAL_DEFAULT 3L
typedef enum { CURLOPT_URL = 1, CURLOPT_FOLLOWLOCATION, CURLOPT_MAXREDIRS, CURLOPT_TIMEOUT, CURLOPT_CONNECTTIMEOUT,
               CURLOPT_NOSIGNAL, CURLOPT_USERAGENT, CURLOPT_WRITEFUNCTION, CURLOPT_WRITEDATA, CURLOPT_CAINFO,
               CURLOPT_SSL_VERIFYPEER, CURLOPT_SSL_VERIFYHOST } CURLoption;
typedef enum { CURLINFO_RESPONSE_CODE = 1 } CURLINFO;
CURL* curl_easy_init(void);
CURLcode curl_easy_setopt(CURL* c, CURLoption o, ...);
CURLcode curl_easy_perform(CURL* c);
CURLcode curl_easy_getinfo(CURL* c, CURLINFO i, ...);
void curl_easy_cleanup(CURL* c);
const char* curl_easy_strerror(CURLcode c);
CURLcode curl_global_init(long f);
void curl_global_cleanup(void);
