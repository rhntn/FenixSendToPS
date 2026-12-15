#ifndef FENIX_TLS_H
#define FENIX_TLS_H

#include <stdint.h>

typedef int32_t (*fx_tls_read_callback)(void *, uint8_t *, uint32_t);
typedef int32_t (*fx_tls_write_callback)(void *, const uint8_t *, uint32_t);

int fx_tls_download_host(const char *host);
typedef struct FxTlsSession FxTlsSession;

FxTlsSession *fx_tls_create(void);
void fx_tls_destroy(FxTlsSession *session);
int32_t fx_tls_start(FxTlsSession *session, const char *host, uint64_t unix_time,
                     const uint8_t *seed, uint32_t seed_length, void *io,
                     fx_tls_read_callback read_callback, fx_tls_write_callback write_callback);
int32_t fx_tls_read(FxTlsSession *session, uint8_t *out, uint32_t length);
int32_t fx_tls_write(FxTlsSession *session, const uint8_t *input, uint32_t length);
int32_t fx_tls_flush(FxTlsSession *session);
int32_t fx_tls_error(const FxTlsSession *session);

#endif
