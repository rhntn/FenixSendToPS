#ifndef FENIX_DOWNLOAD_FORMAT_H
#define FENIX_DOWNLOAD_FORMAT_H

#include "bytes.h"

enum {
    FENIX_URL_CAPACITY = 2048,
    FENIX_ETAG_CAPACITY = 128,
    FENIX_DOWNLOAD_PATH_CAPACITY = 104,
    FENIX_RESUME_PAYLOAD = 24 + 2 * FENIX_URL_CAPACITY + FENIX_ETAG_CAPACITY,
    FENIX_RESUME_SIZE = FENIX_RESUME_PAYLOAD + 4,
};

#define FENIX_TRANSFER_LENGTH_UNKNOWN UINT64_MAX
#ifdef FENIX_FIXTURE_DOWNLOAD
#define FENIX_DOWNLOAD_DIRECTORY "/dev_hdd0/tmp/fenix-c-receive"
#else
#define FENIX_DOWNLOAD_DIRECTORY "/dev_hdd0/game/FENIX0003/USRDIR/downloads"
#endif

typedef struct {
    uint64_t offset, total;
    unsigned slot;
    uint8_t target[FENIX_URL_CAPACITY];
    uint8_t etag[FENIX_ETAG_CAPACITY];
} FenixResume;

bool fenix_download_scheme(FenixBytes url, bool *secure);
bool fenix_download_expects_package(FenixBytes url);
bool fenix_package_size(FenixBytes header, uint64_t *length);
bool fenix_update_package_header(FenixBytes header, uint64_t expected);
bool fenix_download_range(FenixBytes value, uint64_t offset, uint64_t *total);
bool fenix_download_strong_etag(FenixBytes value);
void fenix_download_path(char out[static FENIX_DOWNLOAD_PATH_CAPACITY], uint32_t id, bool pkg, bool partial);
void fenix_package_path(char out[static FENIX_DOWNLOAD_PATH_CAPACITY], uint32_t id);
void fenix_game_package_path(char out[static FENIX_DOWNLOAD_PATH_CAPACITY], uint32_t group,
                             uint32_t id, uint16_t ordinal);
bool fenix_resume_decode(FenixResume *resume, FenixBytes record,
                         const uint8_t url[static FENIX_URL_CAPACITY], unsigned slot,
                         uint64_t partial_length, FenixBytes partial_header, bool pkg);
void fenix_resume_encode(const FenixResume *resume, const uint8_t url[static FENIX_URL_CAPACITY],
                          uint8_t data[static FENIX_RESUME_SIZE]);

#endif
