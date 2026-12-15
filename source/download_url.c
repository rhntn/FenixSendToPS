#include "download_url.h"
#include "text.h"

#include <string.h>

static FenixBytes sub(FenixBytes bytes, size_t start, size_t end)
{
    return (FenixBytes){start ? bytes.data + start : bytes.data, end - start};
}

static FenixBytes until_any(FenixBytes bytes, const char *characters)
{
    for (size_t i = 0; i < bytes.size; ++i) {
        if (bytes.data[i] && strchr(characters, bytes.data[i])) { return sub(bytes, 0, i); }
    }
    return bytes;
}

static bool begins(FenixBytes bytes, const char *prefix)
{
    size_t size = strlen(prefix);
    return bytes.size >= size && (!size || !memcmp(bytes.data, prefix, size));
}

static bool ends(FenixBytes bytes, const char *suffix)
{
    size_t size = strlen(suffix);
    return bytes.size >= size && (!size || !memcmp(bytes.data + bytes.size - size, suffix, size));
}

static bool equals(FenixBytes bytes, const char *value)
{
    return fenix_text_equal(bytes, fenix_text(value));
}

static uint8_t lower_ascii(uint8_t ch) { return ch >= 'A' && ch <= 'Z' ? ch | 0x20 : ch; }

static bool ascii_equal(FenixBytes bytes, const char *lower)
{
    if (bytes.size != strlen(lower)) { return false; }
    for (size_t i = 0; i < bytes.size; ++i) {
        if (lower_ascii(bytes.data[i]) != (uint8_t)lower[i]) { return false; }
    }
    return true;
}

static bool ascii_suffix(FenixBytes bytes, const char *suffix)
{
    size_t size = strlen(suffix);
    return bytes.size > size && ascii_equal(sub(bytes, bytes.size - size, bytes.size), suffix);
}

static bool alnum_ascii(uint8_t ch)
{
    return (ch >= '0' && ch <= '9') || (lower_ascii(ch) >= 'a' && lower_ascii(ch) <= 'z');
}

static bool space_ascii(uint8_t ch)
{
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f';
}

static FenixBytes trim_left(FenixBytes bytes)
{
    size_t start = 0;
    while (start < bytes.size && space_ascii(bytes.data[start])) { ++start; }
    return sub(bytes, start, bytes.size);
}

static FenixBytes split(FenixBytes *bytes, uint8_t separator)
{
    size_t end = 0;
    while (end < bytes->size && bytes->data[end] != separator) { ++end; }
    FenixBytes value = sub(*bytes, 0, end);
    *bytes = sub(*bytes, end + (end < bytes->size), bytes->size);
    return value;
}

static FenixBytes host_of(FenixBytes url)
{
    size_t start = until_any(url, ":").size;
    if (url.size - start < 3) { return (FenixBytes){0}; }
    return until_any(sub(url, start + 3, url.size), "/?#");
}

static bool add_part(uint8_t output[static FENIX_URL_CAPACITY], size_t *offset, FenixBytes value)
{
    if (value.size >= FENIX_URL_CAPACITY - *offset) { return false; }
    if (value.size) { memcpy(output + *offset, value.data, value.size); }
    *offset += value.size;
    return true;
}

static bool assemble(uint8_t output[static FENIX_URL_CAPACITY], const FenixBytes *parts, size_t count)
{
    size_t offset = 0;
    memset(output, 0, FENIX_URL_CAPACITY);
    for (size_t i = 0; i < count; ++i) {
        if (!add_part(output, &offset, parts[i])) { return false; }
    }
    return true;
}

bool fenix_http_uri(FenixBytes url, FenixHttpUri *uri)
{
    bool secure;
    if (!fenix_download_scheme(url, &secure)) { return false; }
    size_t start = secure ? 8 : 7;
    FenixBytes remaining = sub(url, start, url.size);
    FenixBytes authority = until_any(remaining, "/?#");
    FenixBytes host = until_any(authority, ":");
    if (!host.size || host.size >= FENIX_HOST_CAPACITY) { return false; }
    for (size_t i = 0; i < host.size; ++i) {
        uint8_t ch = host.data[i];
        if (!alnum_ascii(ch) && ch != '.' && ch != '-') { return false; }
    }
    unsigned port = secure ? 443 : 80;
    if (host.size < authority.size) {
        size_t index = host.size + 1;
        if (index == authority.size) { return false; }
        port = 0;
        while (index < authority.size) {
            unsigned digit = (unsigned)authority.data[index++] - '0';
            if (digit > 9 || port > (UINT16_MAX - digit) / 10) { return false; }
            port = port * 10 + digit;
        }
        if (!port) { return false; }
    }
    FenixBytes resource = until_any(sub(remaining, authority.size, remaining.size), "#");
    size_t separator = !resource.size || resource.data[0] != '/';
    memset(uri, 0, sizeof(*uri));
    uri->secure = secure;
    uri->port = (uint16_t)port;
    for (size_t i = 0; i < host.size; ++i) { uri->host[i] = lower_ascii(host.data[i]); }
    if (separator) { uri->path[0] = '/'; }
    if (resource.size) { memcpy(uri->path + separator, resource.data, resource.size); }
    return true;
}

bool fenix_download_redirect(FenixBytes current, FenixBytes location, uint8_t output[static FENIX_URL_CAPACITY])
{
    location = until_any(location, "#");
    if (!location.size) { return false; }
    for (size_t i = 0; i < location.size; ++i) {
        if (location.data[i] <= 32 || location.data[i] == 127) { return false; }
    }
    bool secure;
    if (!fenix_download_scheme(current, &secure)) { return false; }
    size_t scheme = secure ? 8 : 7;
    FenixBytes prefix = {0};
    if (begins(location, "//")) {
        prefix = sub(current, 0, scheme - 2);
    } else if (begins(location, "/")) {
        prefix = sub(current, 0, scheme + until_any(sub(current, scheme, current.size), "/?#").size);
    } else if (begins(location, "?")) {
        prefix = until_any(current, "?#");
    } else {
        bool next_secure;
        if (!fenix_download_scheme(location, &next_secure) || (secure && !next_secure)) { return false; }
    }
    return assemble(output, (FenixBytes[]){prefix, location}, 2);
}

static bool safe_token(FenixBytes value)
{
    for (size_t i = 0; i < value.size; ++i) {
        uint8_t ch = value.data[i];
        if (!alnum_ascii(ch) && ch != '-' && ch != '_') { return false; }
    }
    return value.size != 0;
}

bool fenix_download_normalize(FenixBytes url, uint8_t output[static FENIX_URL_CAPACITY])
{
    url = until_any(url, "#");
    bool secure;
    if (!fenix_download_scheme(url, &secure)) { return false; }
    FenixBytes authority = host_of(url);
    FenixBytes host = until_any(authority, ":");
    if (host.size != authority.size && !equals(sub(authority, host.size, authority.size), secure ? ":443" : ":80")) {
        return assemble(output, &url, 1);
    }
    FenixBytes rest = sub(url, secure ? 8 : 7, url.size);
    FenixBytes resource = sub(rest, authority.size, rest.size);
    FenixBytes query = resource;
    FenixBytes path = split(&query, '?');
    FenixBytes https = fenix_text("https://");
    if (ascii_equal(host, "www.dropbox.com") || ascii_equal(host, "dropbox.com")) {
        size_t at = 0;
        memset(output, 0, FENIX_URL_CAPACITY);
        if (!add_part(output, &at, https) || !add_part(output, &at, host) ||
            !add_part(output, &at, path) || !add_part(output, &at, fenix_text("?dl=1"))) { return false; }
        while (query.size) {
            FenixBytes arg = split(&query, '&');
            if (!arg.size || begins(arg, "dl=") || begins(arg, "raw=")) { continue; }
            if (!add_part(output, &at, fenix_text("&")) || !add_part(output, &at, arg)) { return false; }
        }
        return true;
    }
    if (equals(host, "drive.google.com") && begins(path, "/file/d/")) {
        FenixBytes id = until_any(sub(path, 8, path.size), "/");
        if (!safe_token(id)) { return false; }
        FenixBytes drive = fenix_text("https://drive.google.com/uc?export=download&id=");
        while (query.size) {
            FenixBytes arg = split(&query, '&');
            if (begins(arg, "resourcekey=")) {
                FenixBytes key = sub(arg, 12, arg.size);
                if (safe_token(key)) {
                    return assemble(output, (FenixBytes[]){drive, id, fenix_text("&resourcekey="), key}, 4);
                }
                break;
            }
        }
        return assemble(output, (FenixBytes[]){drive, id}, 2);
    }
    if (ascii_equal(host, "www.mediafire.com") || ascii_equal(host, "mediafire.com") ||
        ascii_equal(host, "archive.org") || ascii_suffix(host, ".archive.org") ||
        ascii_suffix(host, ".dropbox.com") || ascii_suffix(host, ".dropboxusercontent.com") ||
        ascii_equal(host, "github.com") || ascii_equal(host, "raw.githubusercontent.com") ||
        ascii_equal(host, "release-assets.githubusercontent.com") || equals(host, "drive.google.com") ||
        equals(host, "docs.google.com") || equals(host, "store.brewology.com")) {
        return assemble(output, (FenixBytes[]){https, host, resource}, 3);
    }
    return assemble(output, &url, 1);
}

bool fenix_download_is_html(FenixBytes bytes)
{
    static const uint8_t bom[] = {0xef, 0xbb, 0xbf};
    static const char *const tags[] = {"<!doctype html", "<html", "<head", "<body", "<script"};
    if (bytes.size >= sizeof(bom) && !memcmp(bytes.data, bom, sizeof(bom))) {
        bytes = sub(bytes, sizeof(bom), bytes.size);
    }
    bytes = trim_left(bytes);
    for (size_t i = 0; i < sizeof(tags) / sizeof(*tags); ++i) {
        size_t length = strlen(tags[i]);
        if (bytes.size >= length && ascii_equal(sub(bytes, 0, length), tags[i])) { return true; }
    }
    return false;
}

static FenixBytes attribute(FenixBytes tag, const char *name)
{
    while ((tag = trim_left(tag)).size) {
        size_t boundary = 0;
        while (boundary < tag.size && !space_ascii(tag.data[boundary]) && tag.data[boundary] != '=') {
            ++boundary;
        }
        if (!boundary) { break; }
        FenixBytes field = sub(tag, 0, boundary);
        tag = trim_left(sub(tag, boundary, tag.size));
        if (!begins(tag, "=")) { continue; }
        tag = trim_left(sub(tag, 1, tag.size));
        if (!tag.size) { break; }
        uint8_t quote = tag.data[0];
        FenixBytes value;
        if (quote == '\'' || quote == '"') {
            tag = sub(tag, 1, tag.size);
            const uint8_t *end = memchr(tag.data, quote, tag.size);
            if (!end) { break; }
            size_t count = (size_t)(end - tag.data);
            value = sub(tag, 0, count);
            tag = sub(tag, count + 1, tag.size);
        } else {
            size_t count = 0;
            while (count < tag.size && !space_ascii(tag.data[count])) { ++count; }
            value = sub(tag, 0, count);
            tag = sub(tag, count, tag.size);
        }
        if (ascii_equal(field, name)) { return value; }
    }
    return (FenixBytes){0};
}

static bool zuko_host(FenixBytes host)
{
    return equals(host, "content.thezukostore.com") || equals(host, "pro.thezukostore.com") ||
        equals(host, "pro.zukostore-9b2.workers.dev");
}

static int base64_digit(uint8_t ch)
{
    if (ch >= 'A' && ch <= 'Z') { return ch - 'A'; }
    if (ch >= 'a' && ch <= 'z') { return ch - 'a' + 26; }
    if (ch >= '0' && ch <= '9') { return ch - '0' + 52; }
    if (ch == '+') { return 62; }
    return ch == '/' ? 63 : -1;
}

static FenixBytes mediafire_encoded_url(FenixBytes value, uint8_t decoded[static FENIX_URL_CAPACITY])
{
    size_t length = value.size;
    while (length && value.data[length - 1] == '=') { --length; }
    size_t padding = value.size - length;
    if (length % 4 == 1 || padding > 2 || (padding && value.size % 4)) { return (FenixBytes){0}; }
    uint32_t accumulator = 0;
    unsigned bits = 0;
    size_t size = 0;
    for (size_t i = 0; i < length; ++i) {
        int digit = base64_digit(value.data[i]);
        if (digit < 0) { return (FenixBytes){0}; }
        accumulator = (accumulator << 6) | (uint32_t)digit;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (size >= FENIX_URL_CAPACITY - 1) { return (FenixBytes){0}; }
            decoded[size++] = (uint8_t)(accumulator >> bits);
        }
    }
    if (accumulator & ((1u << bits) - 1)) { return (FenixBytes){0}; }
    return (FenixBytes){decoded, size};
}

static bool mediafire_download(FenixBytes address)
{
    if (!begins(address, "https://")) { return false; }
    FenixBytes host = host_of(address);
    FenixBytes label = until_any(host, ".");
    if (label.size == host.size || !begins(label, "download") ||
        !ascii_equal(sub(host, label.size, host.size), ".mediafire.com")) { return false; }
    for (size_t i = sizeof("download") - 1; i < label.size; ++i) {
        if (label.data[i] < '0' || label.data[i] > '9') { return false; }
    }
    return true;
}

bool fenix_download_share_target(FenixBytes current, FenixBytes page, uint8_t output[static FENIX_URL_CAPACITY])
{
    FenixBytes host = host_of(current);
    bool mediafire = ascii_equal(host, "www.mediafire.com") || ascii_equal(host, "mediafire.com");
    bool brewology = equals(host, "store.brewology.com") &&
        fenix_text_contains(current, fenix_text("ahomebrew.php"));
    if (page.size > FENIX_SHARE_PAGE_LIMIT || (!mediafire && !brewology && !zuko_host(host))) { return false; }
    uint8_t decoded[FENIX_URL_CAPACITY], target[FENIX_URL_CAPACITY];
    bool found = false;
    while (page.size) {
        FenixBytes tag = split(&page, '<');
        if (tag.size < 2 || lower_ascii(tag.data[0]) != 'a' || !space_ascii(tag.data[1])) { continue; }
        tag = until_any(sub(tag, 1, tag.size), ">");
        if (mediafire && !equals(attribute(tag, "id"), "downloadButton")) { continue; }
        FenixBytes href = attribute(tag, "href");
        size_t length = 0;
        while (href.size && length < FENIX_URL_CAPACITY - 1) {
            bool amp = begins(href, "&amp;");
            decoded[length++] = amp ? '&' : href.data[0];
            href = sub(href, amp ? 5 : 1, href.size);
        }
        bool resolved = !href.size && fenix_download_redirect(current, (FenixBytes){decoded, length}, target);
        if (mediafire && (!resolved || !mediafire_download(fenix_text((const char *)target)))) {
            FenixBytes url = mediafire_encoded_url(attribute(tag, "data-scrambled-url"), decoded);
            resolved = url.size && fenix_download_redirect(current, url, target);
        }
        if (!resolved) { continue; }
        FenixBytes address = fenix_text((const char *)target);
        FenixBytes destination = host_of(address), resource = until_any(address, "?");
        bool approved = mediafire ? mediafire_download(address) : brewology ? fenix_text_equal(destination, host) &&
            ends(resource, "/get/homebrew.php") : zuko_host(destination) && resource.size >= 4 &&
            ascii_equal(sub(resource, resource.size - 4, resource.size), ".pkg");
        if (!approved || fenix_text_equal(address, current)) { continue; }
        if (found && memcmp(target, output, FENIX_URL_CAPACITY)) { return false; }
        memcpy(output, target, FENIX_URL_CAPACITY);
        found = true;
    }
    return found;
}
