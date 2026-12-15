#include "fx_tls.h"

#include <limits.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "bearssl.h"
#include "fx_tls_roots.inc"

/* Both certificate key types are needed for the GitHub and CDN endpoints. */
static const uint16_t suites[] = {
    BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
    BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256
};

struct FxTlsSession {
    br_ssl_client_context ssl;
    br_x509_minimal_context x509;
    br_sslio_context ssl_io;
    uint8_t buffer[BR_SSL_BUFSIZE_BIDI];
    fx_tls_read_callback read_callback;
    fx_tls_write_callback write_callback;
    void *io;
    int error;
    int active;
};

static int equal_name(const char *left, const char *right)
{
    while (*left == *right) {
        if (*left == '\0') {
            return 1;
        }
        ++left;
        ++right;
    }
    return 0;
}

enum { OTHER_HOST, ARCHIVE_HOST, MEDIAFIRE_HOST, DROPBOX_HOST };

static int host_suffix(const char *host, const char *suffix)
{
    size_t length = strlen(host), tail = strlen(suffix);
    return length > tail && equal_name(host + length - tail, suffix);
}

int fx_tls_download_host(const char *host)
{
    if (equal_name(host, "archive.org") || host_suffix(host, ".archive.org")) { return ARCHIVE_HOST; }
    if (equal_name(host, "mediafire.com") || host_suffix(host, ".mediafire.com")) { return MEDIAFIRE_HOST; }
    if (equal_name(host, "dropbox.com") || host_suffix(host, ".dropbox.com") ||
        host_suffix(host, ".dropboxusercontent.com")) { return DROPBOX_HOST; }
    return OTHER_HOST;
}

static const br_x509_trust_anchor *select_anchors(const char *host, size_t *count)
{
    const int github = equal_name(host, "github.com");
    const int raw = equal_name(host, "raw.githubusercontent.com");
    const int assets = equal_name(host, "release-assets.githubusercontent.com");
    const int download = fx_tls_download_host(host);
    if (!github && !raw && !assets && !download) {
        return NULL;
    }
#ifdef FENIX_TLS_TEST_ROOT
    *count = 1;
    return fixture_roots;
#else
    if (download == ARCHIVE_HOST) {
        *count = sizeof(archive_roots) / sizeof(archive_roots[0]);
        return archive_roots;
    }
    if (download == MEDIAFIRE_HOST) {
        *count = sizeof(mediafire_roots) / sizeof(mediafire_roots[0]);
        return mediafire_roots;
    }
    if (download == DROPBOX_HOST) {
        *count = sizeof(dropbox_roots) / sizeof(dropbox_roots[0]);
        return dropbox_roots;
    }
    *count = raw ? 1 : sizeof(production_roots) / sizeof(production_roots[0]);
    return production_roots;
#endif
}

static int low_read(void *context, unsigned char *out, size_t length)
{
    FxTlsSession *session = context;
    int32_t result;
    if (length > INT_MAX) {
        return -1;
    }
    result = session->read_callback(session->io, out, (uint32_t)length);
    return result <= 0 || (uint32_t)result > length ? -1 : result;
}

static int low_write(void *context, const unsigned char *input, size_t length)
{
    FxTlsSession *session = context;
    int32_t result;
    if (length > INT_MAX) {
        return -1;
    }
    result = session->write_callback(session->io, input, (uint32_t)length);
    return result <= 0 || (uint32_t)result > length ? -1 : result;
}

static int32_t fail(FxTlsSession *session, int default_error)
{
    int error = br_ssl_engine_last_error(&session->ssl.eng);
    session->error = error == BR_ERR_OK ? default_error : error;
    return -1;
}

int32_t fx_tls_start(FxTlsSession *session, const char *host, uint64_t unix_time,
    const uint8_t *seed, uint32_t seed_length, void *io,
    fx_tls_read_callback read_callback, fx_tls_write_callback write_callback)
{
    const uint32_t unix_epoch_day = 719528;
    const uint32_t day_seconds = 86400;
    const br_x509_trust_anchor *anchors;
    size_t anchor_count;
    uint64_t days;

    days = unix_time / day_seconds;
    if (host == NULL || seed == NULL || seed_length < 32
        || read_callback == NULL || write_callback == NULL
        || unix_time == 0 || days > UINT32_MAX - unix_epoch_day) {
        return fail(session, BR_ERR_BAD_PARAM);
    }
    anchors = select_anchors(host, &anchor_count);
    if (anchors == NULL) {
        return fail(session, BR_ERR_BAD_SNI);
    }

    br_ssl_client_init_full(&session->ssl, &session->x509, anchors, anchor_count);
    br_ssl_engine_set_versions(&session->ssl.eng, BR_TLS12, BR_TLS12);
    br_ssl_engine_set_suites(&session->ssl.eng, suites, sizeof(suites) / sizeof(suites[0]));
    br_ssl_engine_set_buffer(&session->ssl.eng, session->buffer, sizeof(session->buffer), 1);
    br_x509_minimal_set_time(&session->x509, unix_epoch_day + (uint32_t)days,
        (uint32_t)(unix_time % day_seconds));
    br_ssl_engine_inject_entropy(&session->ssl.eng, seed, seed_length);
    if (!br_ssl_client_reset(&session->ssl, host, 0)) {
        return fail(session, BR_ERR_BAD_STATE);
    }

    session->read_callback = read_callback;
    session->write_callback = write_callback;
    session->io = io;
    br_sslio_init(&session->ssl_io, &session->ssl.eng, low_read, session, low_write, session);
    session->active = 1;
    return 0;
}

int32_t fx_tls_read(FxTlsSession *session, uint8_t *out, uint32_t length)
{
    int result;
    if (!session->active || out == NULL || length > INT_MAX) {
        return fail(session, BR_ERR_BAD_PARAM);
    }
    if (length == 0) {
        return 0;
    }
    result = br_sslio_read(&session->ssl_io, out, length);
    if (result >= 0) {
        return result;
    }
    if (br_ssl_engine_current_state(&session->ssl.eng) == BR_SSL_CLOSED
        && br_ssl_engine_last_error(&session->ssl.eng) == BR_ERR_OK) {
        return 0;
    }
    return fail(session, BR_ERR_IO);
}

int32_t fx_tls_write(FxTlsSession *session, const uint8_t *input, uint32_t length)
{
    if (!session->active || input == NULL || length > INT_MAX) {
        return fail(session, BR_ERR_BAD_PARAM);
    }
    if (length != 0 && br_sslio_write_all(&session->ssl_io, input, length) < 0) {
        return fail(session, BR_ERR_IO);
    }
    return (int32_t)length;
}

int32_t fx_tls_flush(FxTlsSession *session)
{
    if (!session->active) {
        return fail(session, BR_ERR_BAD_STATE);
    }
    return br_sslio_flush(&session->ssl_io) < 0 ? fail(session, BR_ERR_IO) : 0;
}

int32_t fx_tls_error(const FxTlsSession *session)
{
    return session->error;
}

FxTlsSession *fx_tls_create(void)
{
    return calloc(1, sizeof(FxTlsSession));
}

void fx_tls_destroy(FxTlsSession *session)
{
    if (!session) { return; }
    volatile uint8_t *bytes = (volatile uint8_t *)session;
    for (size_t i = 0; i < sizeof(*session); ++i) { bytes[i] = 0; }
    free(session);
}

/* BearSSL uses strlen in freestanding builds. */
size_t strlen(const char *text)
{
    const char *end = text;
    while (*end != '\0') {
        ++end;
    }
    return (size_t)(end - text);
}
