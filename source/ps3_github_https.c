#include "ps3_github_https.h"
#include <stdatomic.h>
#include <sys/timer.h>
#include "text.h"
#include "fx_tls.h"
#include "net_io.h"

#include <net/net.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <string.h>
#include <sys/lv2_syscall.h>
#include <sys/socket.h>
#include <sys/sys_time.h>
#include <time.h>

enum { IO_TIMEOUT_MS = 5000, CONNECT_TIMEOUT_MS = 2500, HEADER_TIMEOUT_MS = 9000, MAX_ADDRESSES = 8 };

static int random_bytes(uint8_t *bytes, size_t size)
{
    lv2syscall3(865, 2, (uintptr_t)bytes, size);
    return_to_user_prog(int);
}

static bool still_waiting(uint64_t deadline, const atomic_int *cancel)
{
    return (!cancel || !atomic_load(cancel)) && sys_time_get_system_time() < deadline;
}

static uint64_t socket_deadline(const FenixGitHubResponse *response)
{
    uint64_t deadline = fenix_net_deadline(IO_TIMEOUT_MS);
    return response->header_deadline && response->header_deadline < deadline ?
           response->header_deadline : deadline;
}

static int32_t socket_read(void *handle, uint8_t *out, uint32_t size)
{
    const FenixGitHubResponse *response = handle;
    return (int32_t)fenix_net_recv(response->socket, out, size, socket_deadline(response), response->cancel);
}

static int32_t socket_write(void *handle, const uint8_t *in, uint32_t size)
{
    const FenixGitHubResponse *response = handle;
    return fenix_net_send_all(response->socket, in, size, socket_deadline(response), response->cancel) ?
           (int32_t)size : -1;
}

static int connect_ip(uint32_t ip, uint64_t deadline, const atomic_int *cancel)
{
    int fd = netSocket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { return -1; }
    struct sockaddr_in remote = {.sin_len = sizeof(remote), .sin_family = AF_INET,
        .sin_port = htons(443), .sin_addr = {.s_addr = ip}};
    int nonblocking = 1;
    if (!netSetSockOpt(fd, SOL_SOCKET, SO_NBIO, &nonblocking, sizeof(nonblocking))) {
        if (!netConnect(fd, (const struct sockaddr *)&remote, sizeof(remote))) { return fd; }
        if (fenix_net_retryable(net_errno)) {
            uint64_t attempt = fenix_net_deadline(CONNECT_TIMEOUT_MS);
            int events = fenix_net_wait(fd, POLLOUT, attempt < deadline ? attempt : deadline, cancel);
            int error = 0;
            socklen_t size = sizeof(error);
            if (events >= 0 && (events & (POLLOUT | POLLHUP | POLLERR | POLLNVAL)) == POLLOUT &&
                !netGetSockOpt(fd, SOL_SOCKET, SO_ERROR, &error, &size) && !error) { return fd; }
        }
    }
    netClose(fd);
    return -1;
}

static int connect_host(const char *host, uint64_t deadline, const atomic_int *cancel)
{
    static atomic_flag resolver = ATOMIC_FLAG_INIT;
    while (atomic_flag_test_and_set_explicit(&resolver, memory_order_acquire)) {
        if (!still_waiting(deadline, cancel)) return -1;
        sys_timer_usleep(1000);
    }
    const struct net_hostent *record = still_waiting(deadline, cancel) ? netGetHostByName(host) : NULL;
    if (!record || record->h_addrtype != AF_INET || record->h_length != 4 || !record->h_addr_list) {
        atomic_flag_clear_explicit(&resolver, memory_order_release);
        return -1;
    }
    uint32_t addresses[MAX_ADDRESSES];
    size_t count = 0;
    const uint32_t *list = (const uint32_t *)(uintptr_t)record->h_addr_list;
    while (count < MAX_ADDRESSES && list[count]) {
        memcpy(&addresses[count], (const void *)(uintptr_t)list[count], 4);
        ++count;
    }
    atomic_flag_clear_explicit(&resolver, memory_order_release);
    for (size_t i = 0; i < count && still_waiting(deadline, cancel); ++i) {
        int socket = connect_ip(addresses[i], deadline, cancel);
        if (socket >= 0) { return socket; }
    }
    return -1;
}

static bool equals(FenixBytes value, const char *text)
{
    return fenix_text_equal(value, fenix_text(text));
}

static bool header_equal(FenixBytes value, const char *text)
{
    if (value.size != strlen(text)) { return false; }
    for (size_t i = 0; i < value.size; ++i) {
        uint8_t x = value.data[i], y = (uint8_t)text[i];
        if (x >= 'A' && x <= 'Z') { x |= 32; }
        if (y >= 'A' && y <= 'Z') { y |= 32; }
        if (x != y) { return false; }
    }
    return true;
}

static FenixBytes line(FenixBytes *input)
{
    const uint8_t *end = input->size ? memchr(input->data, '\n', input->size) : NULL;
    size_t size = end ? (size_t)(end - input->data) : input->size;
    FenixBytes value = {input->data, size};
    size_t consumed = size + (end != NULL);
    input->data += consumed;
    input->size -= consumed;
    if (size && value.data[size - 1] == '\r') { --value.size; }
    return value;
}

static bool field(FenixBytes row, FenixBytes *key, FenixBytes *value)
{
    const uint8_t *colon = row.size ? memchr(row.data, ':', row.size) : NULL;
    if (!colon || colon == row.data) { return false; }
    size_t size = (size_t)(colon - row.data);
    *key = (FenixBytes){row.data, size};
    for (size_t i = 0; i < size; ++i) {
        uint8_t x = key->data[i], lower = x | 32;
        if (!(lower >= 'a' && lower <= 'z') && !(x >= '0' && x <= '9') && x != '-') { return false; }
    }
    *value = (FenixBytes){colon + 1, row.size - size - 1};
    while (value->size && (value->data[0] == ' ' || value->data[0] == '\t')) {
        ++value->data;
        --value->size;
    }
    while (value->size && (value->data[value->size - 1] == ' ' || value->data[value->size - 1] == '\t')) {
        --value->size;
    }
    for (size_t i = 0; i < value->size; ++i) {
        uint8_t x = value->data[i];
        if (x < 32 && x != '\t') { return false; }
        if (x == 127) { return false; }
    }
    return true;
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

static bool read_header(FenixGitHubResponse *response)
{
    while (response->filled < sizeof(response->data) && !response->cursor) {
        size_t start = response->filled > 3 ? response->filled - 3 : 0;
        uint32_t capacity = sizeof(response->data) - response->filled;
        int count = fx_tls_read(response->tls, response->data + response->filled, capacity);
        if (count <= 0 || (uint32_t)count > capacity) { return false; }
        response->filled += (size_t)count;
        for (size_t i = start; i + 4 <= response->filled; ++i) {
            if (!memcmp(response->data + i, "\r\n\r\n", 4)) {
                response->head = i;
                response->cursor = i + 4;
                break;
            }
        }
    }
    if (!response->cursor) { return false; }
    FenixBytes lines = {response->data, response->head};
    FenixBytes first = line(&lines);
    uint64_t code;
    if (first.size < 13 || (memcmp(first.data, "HTTP/1.0 ", 9) && memcmp(first.data, "HTTP/1.1 ", 9)) ||
        first.data[12] != ' ' || !decimal((FenixBytes){first.data + 9, 3}, &code) || code < 200 || code > 599) {
        return false;
    }
    response->status = (int)code;
    bool has_length = false;
    bool reads_body = code >= 200 && code < 300;
    while (lines.size) {
        FenixBytes key, value;
        if (!field(line(&lines), &key, &value)) { return false; }
        if (reads_body && header_equal(key, "Content-Length")) {
            if (has_length || !decimal(value, &response->length) || response->length == UINT64_MAX) { return false; }
            has_length = true;
        } else if (reads_body && (header_equal(key, "Transfer-Encoding") ||
                   (header_equal(key, "Content-Encoding") && !header_equal(value, "identity")))) { return false; }
    }
    response->remaining = reads_body ? response->length : 0;
    return !reads_body || response->filled - response->cursor <= response->remaining;
}

static bool send_text(FxTlsSession *session, const char *text)
{
    uint32_t size = (uint32_t)strlen(text);
    return fx_tls_write(session, (const uint8_t *)text, size) == (int32_t)size;
}

int fenix_github_get(FenixBytes address, const char *range, const char *etag,
                     const atomic_int *cancel, FenixGitHubResponse *response)
{
    *response = (FenixGitHubResponse){.socket = -1, .length = UINT64_MAX, .remaining = UINT64_MAX,
        .header_deadline = fenix_net_deadline(HEADER_TIMEOUT_MS), .cancel = cancel};
    FenixHttpUri uri;
    if (!fenix_http_uri(address, &uri) || !uri.secure || uri.port != 443 || address.size < 10 ||
        memchr(address.data, '#', address.size)) { return -1; }
    FenixBytes authority = fenix_text(uri.host);
    bool raw = equals(authority, "raw.githubusercontent.com");
    bool latest = equals(authority, "github.com") &&
        !strncmp(uri.path, "/rhntn/FenixStore/releases/latest?", sizeof("/rhntn/FenixStore/releases/latest?") - 1);
    if (!raw && !equals(authority, "github.com") && !equals(authority, "release-assets.githubusercontent.com") &&
        !fx_tls_download_host(uri.host)) {
        return -1;
    }
    for (const unsigned char *ch = (const unsigned char *)uri.path; *ch; ++ch) {
        if (*ch < 33 || *ch > 126) { return -1; }
    }
    time_t now = time(NULL);
    uint8_t seed[32];
    if (now <= 0 || random_bytes(seed, sizeof(seed))) { return -1; }
    int fd = connect_host(uri.host, response->header_deadline, cancel);
    if (fd < 0) { return -1; }
    response->socket = fd;
    response->active = true;
    FxTlsSession *session = fx_tls_create();
    if (!session) {
        memset(seed, 0, sizeof(seed));
        fenix_github_close(response);
        return -1;
    }
    response->tls = session;
    int initialized = fx_tls_start(session, uri.host, (uint64_t)now, seed, sizeof(seed),
                                    response, socket_read, socket_write);
    memset(seed, 0, sizeof(seed));
    if (!initialized && send_text(session, "GET ") && send_text(session, uri.path) && send_text(session, " HTTP/1.0\r\nHost: ") &&
        send_text(session, uri.host) && send_text(session, "\r\nAccept-Encoding: identity\r\nConnection: close\r\n") &&
        (!(raw || latest) || send_text(session, "Cache-Control: no-cache\r\n")) &&
        (!range || (send_text(session, "Range: ") && send_text(session, range) && send_text(session, "\r\n"))) &&
        (!etag || (send_text(session, "If-Range: ") && send_text(session, etag) && send_text(session, "\r\n"))) &&
        send_text(session, "\r\n") && !fx_tls_flush(session) && read_header(response)) {
        response->header_deadline = 0;
        return 0;
    }
    int error = fx_tls_error(session);
    fenix_github_close(response);
    return error ? -error : -1;
}

void fenix_github_close(FenixGitHubResponse *response)
{
    if (!response->active) { return; }
    fx_tls_destroy(response->tls);
    response->tls = NULL;
    netClose(response->socket);
    response->active = false;
}

int fenix_github_read(FenixGitHubResponse *response, uint8_t *out, size_t capacity, size_t *count)
{
    *count = 0;
    if (!response->active) { return -1; }
    if (capacity > response->remaining) { capacity = (size_t)response->remaining; }
    if (!capacity) { return 0; }
    if (response->cursor < response->filled) {
        size_t available = response->filled - response->cursor;
        *count = available < capacity ? available : capacity;
        memcpy(out, response->data + response->cursor, *count);
        response->cursor += *count;
    } else {
        if (capacity > INT32_MAX) { capacity = INT32_MAX; }
        int32_t received = fx_tls_read(response->tls, out, (uint32_t)capacity);
        if (received < 0 || (size_t)received > capacity) { return -1; }
        *count = (size_t)received;
    }
    if (response->remaining != UINT64_MAX) {
        if (!*count) { return -1; }
        response->remaining -= *count;
    }
    return 0;
}

bool fenix_github_header(const FenixGitHubResponse *response, const char *name, char *out, size_t capacity)
{
    FenixBytes lines = {response->data, response->head};
    line(&lines);
    while (lines.size) {
        FenixBytes key, value;
        if (!field(line(&lines), &key, &value)) { return false; }
        if (header_equal(key, name)) {
            if (value.size >= capacity) { return false; }
            memcpy(out, value.data, value.size);
            out[value.size] = '\0';
            return true;
        }
    }
    return false;
}
