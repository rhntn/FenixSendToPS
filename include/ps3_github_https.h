#ifndef FENIX_PS3_GITHUB_HTTPS_H
#define FENIX_PS3_GITHUB_HTTPS_H

#include "download_url.h"
#include "fx_tls.h"
#include <stdatomic.h>

typedef struct {
    uint8_t data[8192];
    size_t head, cursor, filled;
    uint64_t length, remaining;
    uint64_t header_deadline;
    int status, socket;
    bool active;
    FxTlsSession *tls;
    const atomic_int *cancel;
} FenixGitHubResponse;

int fenix_github_get(FenixBytes address, const char *range, const char *etag,
                     const atomic_int *cancel, FenixGitHubResponse *response);
void fenix_github_close(FenixGitHubResponse *response);
int fenix_github_read(FenixGitHubResponse *response, uint8_t *out, size_t capacity, size_t *count);
bool fenix_github_header(const FenixGitHubResponse *response, const char *name, char *out, size_t capacity);

#endif
