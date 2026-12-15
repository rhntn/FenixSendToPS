#include "download_format.h"
#include "text.h"

#include <string.h>

static const uint8_t pkg_magic[] = {0x7f, 'P', 'K', 'G'};
static const char download_dir[] = FENIX_DOWNLOAD_DIRECTORY "/";
static const char package_dir[] = "/dev_hdd0/packages/";
static const char prefix[] = "fenix-";

static bool begins(FenixBytes bytes, const char *value)
{
    size_t length = strlen(value);
    return bytes.size >= length && !memcmp(bytes.data, value, length);
}

bool fenix_download_scheme(FenixBytes url, bool *secure)
{
    if (!url.size || url.size >= FENIX_URL_CAPACITY) { return false; }
    for (size_t i = 0; i < url.size; ++i) {
        if (url.data[i] <= 32 || url.data[i] == 127) { return false; }
    }
    if (url.size > 8 && begins(url, "https://")) { *secure = true; return true; }
    if (url.size > 7 && begins(url, "http://")) { *secure = false; return true; }
    return false;
}

static bool ends_ascii_case(FenixBytes url, const char *value)
{
    size_t length = strlen(value);
    if (url.size < length) { return false; }
    const uint8_t *tail = url.data + url.size - length;
    for (size_t i = 0; i < length; ++i) {
        unsigned letter = tail[i];
        if (letter >= 'A' && letter <= 'Z') { letter |= 0x20; }
        if (letter != (unsigned char)value[i]) { return false; }
    }
    return true;
}

bool fenix_download_expects_package(FenixBytes url)
{
    FenixBytes resource = fenix_text_before(fenix_text_before(url, fenix_text("?")), fenix_text("#"));
    return ends_ascii_case(resource, ".pkg") || ends_ascii_case(resource, ".pkg/file");
}

bool fenix_package_size(FenixBytes header, uint64_t *length)
{
    if (header.size < 32 || memcmp(header.data, pkg_magic, sizeof(pkg_magic))) { return false; }
    uint64_t size = 0;
    for (size_t i = 24; i < 32; ++i) { size = (size << 8) | header.data[i]; }
    if (size < 32) { return false; }
    *length = size;
    return true;
}

bool fenix_update_package_header(FenixBytes header, uint64_t expected)
{
    static const char content_id[] = "UP0001-FENIX0003_00-0000000000000000";
    uint64_t size;
    return expected >= 96 && header.size >= 96 && fenix_package_size(header, &size) &&
        size == expected && !memcmp(header.data + 48, content_id, sizeof(content_id));
}

static bool decimal(FenixBytes value, uint64_t *number)
{
    if (!value.size) { return false; }
    uint64_t total = 0;
    for (size_t i = 0; i < value.size; ++i) {
        unsigned digit = (unsigned)value.data[i] - '0';
        if (digit > 9 || total > (UINT64_MAX - digit) / 10) { return false; }
        total = total * 10 + digit;
    }
    *number = total;
    return true;
}

bool fenix_download_range(FenixBytes value, uint64_t offset, uint64_t *total)
{
    if (!begins(value, "bytes ")) { return false; }
    value.data += 6;
    value.size -= 6;
    const uint8_t *dash = memchr(value.data, '-', value.size);
    const uint8_t *slash = memchr(value.data, '/', value.size);
    if (!dash || !slash || dash >= slash) { return false; }
    uint64_t start, end, length;
    if (!decimal((FenixBytes){value.data, (size_t)(dash - value.data)}, &start) ||
        !decimal((FenixBytes){dash + 1, (size_t)(slash - dash - 1)}, &end) ||
        !decimal((FenixBytes){slash + 1, value.size - (size_t)(slash - value.data) - 1}, &length) ||
        start != offset || end < start || end == UINT64_MAX || length != end + 1) { return false; }
    *total = length;
    return true;
}

bool fenix_download_strong_etag(FenixBytes value)
{
    if (value.size < 2 || value.data[0] != '"' || value.data[value.size - 1] != '"') { return false; }
    for (size_t i = 1; i + 1 < value.size; ++i) {
        uint8_t byte = value.data[i];
        if (byte < 33 || byte == 127 || byte == '"') { return false; }
    }
    return true;
}

static char *append(char *out, const char *word)
{
    size_t size = strlen(word);
    memcpy(out, word, size);
    return out + size;
}

static char *write_hex_id(char *out, uint32_t id)
{
    static const char digits[] = "0123456789abcdef";
    for (unsigned i = 0; i < 8; ++i) { out[i] = digits[(id >> (28 - 4 * i)) & 15]; }
    return out + 8;
}

void fenix_download_path(char out[static FENIX_DOWNLOAD_PATH_CAPACITY], uint32_t id, bool pkg, bool partial)
{
    memset(out, 0, FENIX_DOWNLOAD_PATH_CAPACITY);
    char *end = write_hex_id(append(append(out, download_dir), prefix), id);
    end = append(end, pkg ? ".pkg" : ".bin");
    if (partial) { append(end, ".part"); }
}

void fenix_package_path(char out[static FENIX_DOWNLOAD_PATH_CAPACITY], uint32_t id)
{
    memset(out, 0, FENIX_DOWNLOAD_PATH_CAPACITY);
    append(write_hex_id(append(append(out, package_dir), prefix), id), ".pkg");
}

void fenix_game_package_path(char out[static FENIX_DOWNLOAD_PATH_CAPACITY], uint32_t group,
                             uint32_t id, uint16_t ordinal)
{
    memset(out, 0, FENIX_DOWNLOAD_PATH_CAPACITY);
    char *end = write_hex_id(append(append(out, package_dir), prefix), group);
    *end++ = '-';
    for (unsigned i = 5; i; --i) {
        end[i - 1] = (char)('0' + ordinal % 10);
        ordinal /= 10;
    }
    end += 5;
    *end++ = '-';
    append(write_hex_id(end, id), ".pkg");
}

static uint32_t crc32(FenixBytes data)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < data.size; ++i) {
        crc ^= data.data[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (UINT32_C(0xedb88320) & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

static bool string_part(const uint8_t *data, size_t capacity, FenixBytes *part)
{
    const uint8_t *end = memchr(data, 0, capacity);
    if (!end) { return false; }
    *part = (FenixBytes){data, (size_t)(end - data)};
    return true;
}

bool fenix_resume_decode(FenixResume *resume, FenixBytes record,
                         const uint8_t url[static FENIX_URL_CAPACITY], unsigned slot,
                         uint64_t partial_length, FenixBytes partial_header, bool pkg)
{
    const uint8_t *data = record.data;
    if (slot > 1 || record.size != FENIX_RESUME_SIZE || memcmp(data, "FNXRSM02", 8) ||
        memcmp(data + 24, url, FENIX_URL_CAPACITY) ||
        crc32((FenixBytes){data, FENIX_RESUME_PAYLOAD}) != fenix_le32(data + FENIX_RESUME_PAYLOAD)) {
        return false;
    }
    uint64_t offset = fenix_le64(data + 8), total = fenix_le64(data + 16);
    const uint8_t *target = data + 24 + FENIX_URL_CAPACITY;
    const uint8_t *etag = target + FENIX_URL_CAPACITY;
    FenixBytes target_view, etag_view;
    bool secure;
    if (!offset || offset > total || offset > partial_length ||
        !string_part(target, FENIX_URL_CAPACITY, &target_view) ||
        !string_part(etag, FENIX_ETAG_CAPACITY, &etag_view) ||
        !fenix_download_strong_etag(etag_view) || !fenix_download_scheme(target_view, &secure)) {
        return false;
    }
    if (pkg || offset >= 32) {
        if (partial_header.size < 32) { return false; }
        if (pkg || !memcmp(partial_header.data, pkg_magic, sizeof(pkg_magic))) {
            uint64_t expected;
            if (offset < 32 || !fenix_package_size(partial_header, &expected) || expected != total) {
                return false;
            }
        }
    }
    resume->offset = offset;
    resume->total = total;
    resume->slot = slot;
    memcpy(resume->target, target, FENIX_URL_CAPACITY);
    memcpy(resume->etag, etag, FENIX_ETAG_CAPACITY);
    return true;
}

void fenix_resume_encode(const FenixResume *resume, const uint8_t url[static FENIX_URL_CAPACITY],
                          uint8_t data[static FENIX_RESUME_SIZE])
{
    memcpy(data, "FNXRSM02", 8);
    fenix_write_le(data + 8, resume->offset, 8);
    fenix_write_le(data + 16, resume->total, 8);
    memcpy(data + 24, url, FENIX_URL_CAPACITY);
    memcpy(data + 24 + FENIX_URL_CAPACITY, resume->target, FENIX_URL_CAPACITY);
    memcpy(data + 24 + 2 * FENIX_URL_CAPACITY, resume->etag, FENIX_ETAG_CAPACITY);
    fenix_write_le(data + FENIX_RESUME_PAYLOAD, crc32((FenixBytes){data, FENIX_RESUME_PAYLOAD}), 4);
}
