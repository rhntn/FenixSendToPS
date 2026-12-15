#include "webman.h"
#include "ps3_github_https.h"
#include "sha256.h"
#include "text.h"
#include <arpa/inet.h>
#include <net/net.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/thread.h>
#include <lv2/sysfs.h>

#define INSTALLER "/dev_hdd0/packages/webMAN_MOD_1.47.50_Installer.pkg"
static const char url[] = "https://github.com/aldostools/webMAN-MOD/releases/download/1.47.50/webMAN_MOD_1.47.50_Installer.pkg";
static const unsigned char digest[] = {
    0x4c,0x4b,0x0b,0x64,0xa5,0xee,0x87,0xf0,0x32,0x86,0xc3,0x76,0xeb,0xcd,0xbd,0x5d,
    0xba,0x41,0x89,0x0e,0xfe,0x86,0x1e,0x64,0x41,0xd7,0x97,0xa2,0x38,0xf8,0x80,0xc4
};
static const size_t installer_size = 14496768;
static atomic_int state, stopping;
static atomic_uint installer_written;
static sys_ppu_thread_t thread;
static bool joinable;

static bool installer_is_ready(void)
{
    sysFSStat info;
    if (sysFsStat(INSTALLER, &info) != 0 || info.st_size != installer_size) return false;
    FILE *file = fopen(INSTALLER, "rb");
    if (!file) return false;
    uint8_t buffer[8192], actual[32];
    size_t size = 0, count;
    FenixSha256 hash;
    fenix_sha256_init(&hash);
    while (!atomic_load(&stopping) && (count = fread(buffer, 1, sizeof(buffer), file)) != 0) {
        size += count;
        fenix_sha256_update(&hash, (FenixBytes){buffer, count});
    }
    bool read_ok = !ferror(file);
    if (fclose(file) != 0) read_ok = false;
    fenix_sha256_finish(&hash, actual);
    return read_ok && size == installer_size && !memcmp(actual, digest, sizeof(digest));
}

static bool request(const char *path, bool probe)
{
    int fd = netSocket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    struct sockaddr_in host = { .sin_len = sizeof(host), .sin_family = AF_INET,
        .sin_port = htons(80), .sin_addr.s_addr = htonl(0x7f000001) };
    int nonblock = 1, error = 0;
    socklen_t size = sizeof(error);
    struct pollfd poll = {.fd = fd, .events = POLLOUT};
    bool ok = netSetSockOpt(fd, SOL_SOCKET, SO_NBIO, &nonblock, sizeof(nonblock)) == 0;
    if (ok && netConnect(fd, (const struct sockaddr *)&host, sizeof(host)) != 0) {
        ok = netPoll(&poll, 1, 1000) == 1 &&
             !netGetSockOpt(fd, SOL_SOCKET, SO_ERROR, &error, &size) && !error;
    }
    char line[960];
    int length = snprintf(line, sizeof(line), "GET %s HTTP/1.0\r\nHost: 127.0.0.1\r\n\r\n", path);
    ok = ok && length > 0 && (size_t)length < sizeof(line) &&
         netSend(fd, line, length, 0) == length;
    if (ok && probe) {
        char reply[4096];
        size_t used = 0;
        poll.events = POLLIN;
        ok = false;
        for (int n = 0; n < 5 && used + 1 < sizeof(reply); ++n) {
            if (netPoll(&poll, 1, 250) != 1) break;
            int got = netRecv(fd, reply + used, sizeof(reply) - used - 1, 0);
            if (got <= 0) break;
            used += got;
            reply[used] = 0;
            if (strstr(reply, "webMAN") && used >= 12 && !memcmp(reply + 9, "200", 3)) {
                ok = strcmp(path, "/wait.ps3?0") != 0 || strstr(reply, "[Lite]") == NULL;
                break;
            }
        }
    }
    netClose(fd);
    return ok;
}

static void worker(void *arg)
{
    if (!arg) {
        atomic_store(&state, request("/wait.ps3?0", true) ? WM_ACTIVE : request("/cpursx.ps3", true) ? WM_LIMITED : WM_ABSENT);
        sysThreadExit(0);
        return;
    }
    char address[FENIX_URL_CAPACITY] = {0};
    memcpy(address, url, sizeof(url));
    bool ok = installer_is_ready();
    for (unsigned i = 0; i < 10 && !ok && !atomic_load(&stopping); ++i) {
        FenixGitHubResponse response = {0};
        int error = fenix_github_get(fenix_text(address), NULL, NULL, &response);
        if (!error && response.status >= 300 && response.status < 400) {
            char location[FENIX_URL_CAPACITY];
            uint8_t target[FENIX_URL_CAPACITY] = {0};
            bool redirect = fenix_github_header(&response, "Location", location, sizeof(location)) &&
                fenix_download_redirect(fenix_text(address), fenix_text(location), target);
            fenix_github_close(&response);
            if (!redirect) break;
            memcpy(address, target, sizeof(address));
            continue;
        }
        if (!error && response.status == 200 && response.length == installer_size) {
            static const char partial[] = INSTALLER ".part";
            sysFsMkdir("/dev_hdd0/packages", 0755);
            FILE *file = fopen(partial, "wb");
            if (file) {
                uint8_t bytes[8192], got_hash[32];
                size_t written = 0;
                FenixSha256 hash;
                fenix_sha256_init(&hash);
                while (written < installer_size && !atomic_load(&stopping)) {
                    size_t got = 0;
                    if (fenix_github_read(&response, bytes, sizeof(bytes), &got) || !got ||
                        got > installer_size - written || fwrite(bytes, 1, got, file) != got) break;
                    fenix_sha256_update(&hash, (FenixBytes){bytes, got});
                    written += got;
                    atomic_store_explicit(&installer_written, (unsigned)written, memory_order_relaxed);
                }
                fenix_sha256_finish(&hash, got_hash);
                int closed = fclose(file);
                ok = !closed && written == installer_size && !memcmp(got_hash, digest, sizeof(digest)) &&
                    rename(partial, INSTALLER) == 0;
                if (!ok) sysFsUnlink(partial);
            }
        }
        fenix_github_close(&response);
        break;
    }
    atomic_store(&state, ok ? WM_READY : WM_FAILED);
    sysThreadExit(0);
}

static void finish(void)
{
    if (joinable) {
        u64 result;
        sysThreadJoin(thread, &result);
        joinable = false;
    }
}

void webman_start(void)
{
    joinable = !sysThreadCreate(&thread, worker, NULL, 1500, 0x18000, THREAD_JOINABLE, "fenix_wm_check");
    if (!joinable) atomic_store(&state, WM_ABSENT);
}

void webman_download(void)
{
    int current = webman_state();
    if (current == WM_CHECKING || current == WM_DOWNLOADING || current == WM_ACTIVE || current == WM_LIMITED) return;
    finish();
    atomic_store_explicit(&installer_written, 0, memory_order_relaxed);
    atomic_store(&state, WM_DOWNLOADING);
    joinable = !sysThreadCreate(&thread, worker, (void *)1, 1500, 0x18000, THREAD_JOINABLE, "fenix_wm_download");
    if (!joinable) atomic_store(&state, WM_FAILED);
}

int webman_state(void) { return atomic_load(&state); }
unsigned webman_download_percent(void)
{
    int current = webman_state();
    if (current == WM_READY) return 100;
    if (current != WM_DOWNLOADING) return 0;
    unsigned written = atomic_load_explicit(&installer_written, memory_order_relaxed);
    if (written >= installer_size) return 99;
    return (unsigned)((uint64_t)written * 100 / installer_size);
}
void webman_stop(void) { atomic_store(&stopping, 1); finish(); }

bool webman_action(const char *path, bool package)
{
    if (webman_state() != WM_ACTIVE) return false;
    static const char hex[] = "0123456789ABCDEF";
    char target[880];
    size_t n = (size_t)snprintf(target, sizeof(target), "/wait.ps3?xmb;/%s", package ? "install_ps3" : "mount.ps3");
    for (const unsigned char *p = (const unsigned char *)path; *p; ++p) {
        unsigned char c = *p;
        if (n + 4 >= sizeof(target)) return false;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            strchr("/-._~", c)) target[n++] = c;
        else { target[n++] = '%'; target[n++] = hex[c >> 4]; target[n++] = hex[c & 15]; }
    }
    target[n] = 0;
    return request(target, false);
}
