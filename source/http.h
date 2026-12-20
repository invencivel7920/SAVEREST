// GET HTTPS pequeno (respostas de API em memoria). Sem libcurl no build, http_available() = false.
#pragma once
#include <stdbool.h>
#include <stddef.h>

bool http_available(void);
void http_init(void);
void http_exit(void);
// 0 = resposta recebida (*status = codigo HTTP); -1 = erro de transporte (err descreve)
int  http_get(const char* url, char* body, size_t cap, long* status, char* err, size_t nerr);
