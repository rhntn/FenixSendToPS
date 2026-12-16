#include "webman.h"
#include "ps3_github_https.h"
#include "sha256.h"
#include "text.h"
#include "net_io.h"
#include <arpa/inet.h>
#include <net/net.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/sys_time.h>
#include <sys/thread.h>
#include <sys/timer.h>
#include <lv2/sysfs.h>

#define INSTALLER "/dev_hdd0/packages/webMAN_MOD_1.47.50_Installer.pkg"
static const char url[] = "https://github.com/aldostools/webMAN-MOD/releases/download/1.47.50/webMAN_MOD_1.47.50_Installer.pkg";
static const unsigned char digest[] = {
    0x4c,0x4b,0x0b,0x64,0xa5,0xee,0x87,0xf0,0x32,0x86,0xc3,0x76,0xeb,0xcd,0xbd,0x5d,
    0xba,0x41,0x89,0x0e,0xfe,0x86,0x1e,0x64,0x41,0xd7,0x97,0xa2,0x38,0xf8,0x80,0xc4
};
static const size_t installer_size = 14496768;
static atomic_int state, stopping;
static atomic_int worker_done = 1;
static atomic_uint installer_written;
static sys_ppu_thread_t thread;
static bool joinable;
static struct {
    atomic_int state;
    sys_ppu_thread_t thread;
    bool joinable, package;
    char path[300];
} action;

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

static bool receive_probe(int fd, const char *path, uint64_t deadline)
{
    char reply[4096];
    size_t used = 0;
    while (used + 1 < sizeof(reply)) {
        ssize_t got = fenix_net_recv(fd, reply + used, sizeof(reply) - used - 1, deadline, &stopping);
        if (got <= 0) break;
        used += (size_t)got;
    }
    reply[used] = 0;
    return used >= 12 && !memcmp(reply, "HTTP/1.", 7) && !memcmp(reply + 9, "200", 3) &&
           strstr(reply, "webMAN") && (strcmp(path, "/wait.ps3?0") || !strstr(reply, "[Lite]"));
}

static bool receive_handoff(const char *receipt, uint64_t deadline)
{
    sysFSStat info;
    while (!atomic_load(&stopping) && sys_time_get_system_time() < deadline) {
        if (sysFsStat(receipt, &info) == 0) {
            sysFsRmdir(receipt);
            return true;
        }
        sys_timer_usleep(50000);
    }
    return false;
}

static bool request(const char *path, const char *receipt)
{
    if (atomic_load(&stopping)) return false;
    uint64_t deadline = fenix_net_deadline(receipt ? 2200 : 1250);
    int fd = netSocket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    struct sockaddr_in host = { .sin_len = sizeof(host), .sin_family = AF_INET,
        .sin_port = htons(80), .sin_addr.s_addr = htonl(0x7f000001) };
    int nonblock = 1, error = 0;
    socklen_t size = sizeof(error);
    bool ok = netSetSockOpt(fd, SOL_SOCKET, SO_NBIO, &nonblock, sizeof(nonblock)) == 0;
    if (ok && netConnect(fd, (const struct sockaddr *)&host, sizeof(host)) != 0) {
        int events = fenix_net_retryable(net_errno) ? fenix_net_wait(fd, POLLOUT, deadline, &stopping) : -1;
        ok = events >= 0 && (events & (POLLOUT | POLLERR | POLLHUP | POLLNVAL)) == POLLOUT &&
             !netGetSockOpt(fd, SOL_SOCKET, SO_ERROR, &error, &size) && !error;
    }
    char line[1072];
    int length = snprintf(line, sizeof(line), "GET %s HTTP/1.0\r\nHost: 127.0.0.1\r\n\r\n", path);
    ok = ok && length > 0 && (size_t)length < sizeof(line) &&
         fenix_net_send_all(fd, line, (size_t)length, deadline, &stopping);
    if (ok) ok = receipt ? receive_handoff(receipt, deadline) : receive_probe(fd, path, deadline);
    netClose(fd);
    return ok;
}

static void worker(void *arg)
{
    if (!arg) {
        atomic_store(&state, request("/wait.ps3?0", NULL) ? WM_ACTIVE : request("/cpursx.ps3", NULL) ? WM_LIMITED : WM_ABSENT);
        atomic_store(&worker_done, 1);
        sysThreadExit(0);
        return;
    }
    char address[FENIX_URL_CAPACITY] = {0};
    memcpy(address, url, sizeof(url));
    bool ok = installer_is_ready();
    for (unsigned i = 0; i < 10 && !ok && !atomic_load(&stopping); ++i) {
        FenixGitHubResponse response = {0};
        int error = fenix_github_get(fenix_text(address), NULL, NULL, &stopping, &response);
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
    atomic_store(&worker_done, 1);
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
    atomic_store(&worker_done, 0);
    joinable = !sysThreadCreate(&thread, worker, NULL, 1500, 0x18000, THREAD_JOINABLE, "fenix_wm_check");
    if (!joinable) {
        atomic_store(&state, WM_ABSENT);
        atomic_store(&worker_done, 1);
    }
}

void webman_download(void)
{
    int current = webman_state();
    if (current == WM_CHECKING || current == WM_DOWNLOADING || current == WM_ACTIVE || current == WM_LIMITED) return;
    finish();
    atomic_store_explicit(&installer_written, 0, memory_order_relaxed);
    atomic_store(&state, WM_DOWNLOADING);
    atomic_store(&worker_done, 0);
    joinable = !sysThreadCreate(&thread, worker, (void *)1, 1500, 0x18000, THREAD_JOINABLE, "fenix_wm_download");
    if (!joinable) {
        atomic_store(&state, WM_FAILED);
        atomic_store(&worker_done, 1);
    }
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
bool webman_action(const char *path, bool package)
{
    if (webman_state() != WM_ACTIVE) return false;
    static const char hex[] = "0123456789ABCDEF";
    char receipt[88], target[1000];
    snprintf(receipt, sizeof(receipt), "/dev_hdd0/game/PSDROP001/USRDIR/.wm-receipt-%llx",
             (unsigned long long)sys_time_get_system_time());
    sysFSStat info;
    if (sysFsStat(receipt, &info) == 0) return false;
    /* webMAN waits for XMB before it can install a PKG. Acknowledge receipt before leaving. */
    int prefix = snprintf(target, sizeof(target), "/mkdir.ps3%s;/wait.ps3?xmb;/%s",
                          receipt, package ? "install_ps3" : "mount.ps3");
    if (prefix < 0 || (size_t)prefix >= sizeof(target)) return false;
    size_t n = (size_t)prefix;
    for (const unsigned char *p = (const unsigned char *)path; *p; ++p) {
        unsigned char c = *p;
        if (n + 4 >= sizeof(target)) return false;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            strchr("/-._~", c)) target[n++] = c;
        else { target[n++] = '%'; target[n++] = hex[c >> 4]; target[n++] = hex[c & 15]; }
    }
    target[n] = 0;
    return request(target, receipt);
}

static void finish_action(void)
{
    if (!action.joinable) return;
    u64 result;
    sysThreadJoin(action.thread, &result);
    action.joinable = false;
}

static void action_worker(void *arg)
{
    (void)arg;
    bool accepted = webman_action(action.path, action.package);
    atomic_store(&action.state, accepted ? WM_ACTION_ACCEPTED : WM_ACTION_FAILED);
    sysThreadExit(0);
}

bool webman_action_start(const char *path, bool package)
{
    if (webman_state() != WM_ACTIVE || webman_action_state() == WM_ACTION_WAITING) return false;
    finish_action();
    int length = snprintf(action.path, sizeof(action.path), "%s", path);
    if (length < 1 || (size_t)length >= sizeof(action.path)) return false;
    action.package = package;
    atomic_store(&action.state, WM_ACTION_WAITING);
    action.joinable = !sysThreadCreate(&action.thread, action_worker, NULL, 1500, 0x10000, THREAD_JOINABLE, "fenix_wm_action");
    if (!action.joinable) atomic_store(&action.state, WM_ACTION_FAILED);
    return action.joinable;
}

int webman_action_state(void) { return atomic_load(&action.state); }
void webman_cancel(void) { atomic_store(&stopping, 1); }
bool webman_stopped(void) { return atomic_load(&worker_done) && webman_action_state() != WM_ACTION_WAITING; }
void webman_stop(void) { finish(); finish_action(); }
