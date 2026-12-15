#ifndef FENIX_DOWNLOAD_URL_H
#define FENIX_DOWNLOAD_URL_H

#include "download_format.h"

enum { FENIX_SHARE_PAGE_LIMIT = 128 * 1024, FENIX_HOST_CAPACITY = 256 };

typedef struct {
    char host[FENIX_HOST_CAPACITY];
    char path[FENIX_URL_CAPACITY];
    uint16_t port;
    bool secure;
} FenixHttpUri;

bool fenix_http_uri(FenixBytes input, FenixHttpUri *uri);
bool fenix_download_normalize(FenixBytes url, uint8_t output[static FENIX_URL_CAPACITY]);
bool fenix_download_redirect(FenixBytes current, FenixBytes location, uint8_t output[static FENIX_URL_CAPACITY]);
bool fenix_download_is_html(FenixBytes bytes);
bool fenix_download_share_target(FenixBytes current, FenixBytes page, uint8_t output[static FENIX_URL_CAPACITY]);

#endif
